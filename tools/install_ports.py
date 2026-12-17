#!/usr/bin/env python3
"""Install the released ogg/vorbis packages for the selected ps2build compiler."""
import argparse
import hashlib
import http.client
import io
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import stat
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile


# The official ps2build releases on GitHub (their API; unauthenticated, as ps2build itself asks).
HOST = "https://api.github.com/repos/ps2build"
LIBRARIES = {"ogg": ("libogg.a",), "vorbis": ("libvorbis.a", "libvorbisfile.a")}


class NoDowngradeRedirects(urllib.request.HTTPRedirectHandler):
    """Follow a redirect from an HTTPS request only to another HTTPS URL."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if urllib.parse.urlsplit(req.full_url).scheme == "https" and urllib.parse.urlsplit(newurl).scheme != "https":
            raise urllib.error.HTTPError(newurl, code, "redirect from HTTPS to a non-HTTPS URL refused", headers, fp)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def download(url, token=None, accept=None):
    request = urllib.request.Request(url, headers={"User-Agent": "RiptOPL-build/1.0"})
    if accept:
        request.add_header("Accept", accept)
    if token:
        # Not copied to a redirect: GitHub sends asset downloads on to a storage host that refuses it.
        request.add_unredirected_header("Authorization", f"Bearer {token}")
    for attempt in range(5):
        try:
            # A private mirror's asset must not be sent on over plain HTTP either.
            opener = urllib.request.build_opener(NoDowngradeRedirects).open if token else urllib.request.urlopen
            with opener(request, timeout=60) as response:
                return response.read()
        except (urllib.error.URLError, TimeoutError, ConnectionError, http.client.IncompleteRead) as error:
            # Any 5xx is transient here, including Cloudflare's 520-524 when the origin is briefly down.
            if isinstance(error, urllib.error.HTTPError) and error.code not in (408, 429) and error.code < 500:
                raise
            if attempt == 4:
                raise
            print(f"retrying {url} after {type(error).__name__}: {error}", flush=True)
            time.sleep(1 << attempt)


def select_asset(release, package, toolchain):
    tag = release["tag_name"]
    names = [f"{package}-{tag}-{toolchain}.zip"]
    if toolchain == "gcc":
        names.append(f"{package}-{tag}.zip")  # Older GCC-only releases.
    for name in names:
        matches = [asset for asset in release.get("assets", []) if asset["name"] == name]
        if len(matches) == 1:
            return matches[0]["browser_download_url"]
    raise ValueError(f"{package} {tag} has no unique {toolchain} package archive")


def unpack(data, destination, package, toolchain="gcc"):
    """Extract one package. Older archives hold it at their root; the official GitHub releases (from
    v2026.11.11) lay it out from the SDK root (packages[-llvm]/world/<package>/...), as ps2build update
    extracts them. Either way only that package's own files land in destination."""
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        for entry in archive.infolist():
            path = PurePosixPath(entry.filename.replace("\\", "/"))
            if path.is_absolute() or ".." in path.parts or ":" in entry.filename or stat.S_ISLNK(entry.external_attr >> 16):
                raise ValueError(f"unsafe package member: {entry.filename}")
        names = {entry.filename.replace("\\", "/") for entry in archive.infolist()}
        prefix = f"{'packages-llvm' if toolchain == 'llvm' else 'packages'}/world/{package}/"
        if not any(name.startswith(prefix) for name in names):
            prefix = ""
        required = {prefix + "package.yaml", *(f"{prefix}lib/{lib}" for lib in LIBRARIES[package])}
        if not required.issubset(names):
            raise ValueError(f"{package} archive is missing its manifest or libraries")
        if not prefix:
            archive.extractall(destination)
            return
        for entry in archive.infolist():
            name = entry.filename.replace("\\", "/")
            if not name.startswith(prefix):
                if prefix.startswith(name) and entry.is_dir():
                    continue  # a parent folder of the package
                raise ValueError(f"package member outside {prefix}: {entry.filename}")
            relative = name[len(prefix):]
            # "<prefix>/tmp/x" leaves "/tmp/x", and Path(destination, "/tmp/x") IS "/tmp/x": a rooted rest
            # would write outside destination. Require the target to resolve inside it.
            target = Path(destination, relative)
            if relative.startswith("/") or not target.resolve().is_relative_to(Path(destination).resolve()):
                raise ValueError(f"unsafe package member: {entry.filename}")
            if entry.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(archive.read(entry))


def mirror_file(repo, release, name):
    """(url, bytes) of one file of a ps2build-mirror release, release being "latest" or a tag.

    The mirror may be a private repository, whose download links need a login. With
    PS2BUILD_SDK_MIRROR_TOKEN set (a token that can read the mirror's contents, from a CI secret) the file
    comes through the GitHub API; without it, from the public download link."""
    token = os.environ.get("PS2BUILD_SDK_MIRROR_TOKEN")
    if not token:
        if release == "latest":
            base = os.environ.get("PS2BUILD_SDK_MIRROR_LATEST_URL") or f"https://github.com/{repo}/releases/latest/download"
        else:
            base = os.environ.get("PS2BUILD_SDK_MIRROR_URL") or f"https://github.com/{repo}/releases/download/{release}"
        return f"{base}/{name}", download(f"{base}/{name}")
    api = os.environ.get("PS2BUILD_SDK_MIRROR_API_URL") or "https://api.github.com"
    if not api.startswith("https://"):
        raise ValueError("the mirror token is sent over HTTPS only")
    path = "latest" if release == "latest" else "tags/" + urllib.parse.quote(release, safe="")
    info = json.loads(download(f"{api}/repos/{repo}/releases/{path}", token, "application/vnd.github+json"))
    ids = [asset.get("id") for asset in info.get("assets", []) if asset.get("name") == name]
    if len(ids) != 1 or not isinstance(ids[0], int):
        raise ValueError(f"ps2build-mirror release {release} has no single asset named {name}")
    url = f"{api}/repos/{repo}/releases/assets/{ids[0]}"
    return url, download(url, token, "application/octet-stream")


def mirror_pin(repo):
    """TAG, SHA256SUMS hash and versions of the newest ps2build-mirror release, from its pin.env."""
    values = {}
    for line in mirror_file(repo, "latest", "pin.env")[1].decode().splitlines():
        name, _, value = line.partition("=")
        if value:
            values[name.strip()] = value.strip().strip('"')
    return values


def mirror_archive(package, version, toolchain):
    """The package from a ps2build-mirror release, or None. Used only when the official releases fail.

    The release is PS2BUILD_EXTRAS_TAG when the pin file names one (a release that holds the packages when
    the SDK's own release does not), else the one the SDK step resolved (PS2BUILD_SDK_TAG), else the newest
    one, whose own version of the package is taken when it is older. The archive must match that release's
    SHA256SUMS, and SHA256SUMS the hash its pin names."""
    if os.environ.get("PS2BUILD_EXTRAS_TAG"):
        tag, sums_sha = os.environ.get("PS2BUILD_EXTRAS_TAG"), os.environ.get("PS2BUILD_EXTRAS_SUMS_SHA256")
    else:
        tag, sums_sha = os.environ.get("PS2BUILD_SDK_TAG"), os.environ.get("PS2BUILD_SDK_SUMS_SHA256")
    repo = os.environ.get("PS2BUILD_SDK_MIRROR") or "NathanNeurotic/old-ps2build-mirror"
    try:
        if not tag or not sums_sha:
            pin = mirror_pin(repo)
            tag, sums_sha = pin.get("PS2BUILD_SDK_TAG"), pin.get("PS2BUILD_SDK_SUMS_SHA256")
            mirrored = pin.get(f"{package.upper()}_VERSION")
            if not tag or not sums_sha or not mirrored:
                raise ValueError("the newest release's pin.env is incomplete")
            if mirrored != version:
                print(f"warning: the newest ps2build-mirror release has {package} {mirrored}, not {version}", flush=True)
            version = mirrored
        if version == "latest":
            return None
        name = f"{package}-{version}-{toolchain}.zip"
        sums = mirror_file(repo, tag, "SHA256SUMS")[1]
        if hashlib.sha256(sums).hexdigest() != sums_sha:
            raise ValueError("SHA256SUMS does not match the pinned hash")
        expected = [line.split()[0] for line in sums.decode().splitlines() if line.endswith("  " + name)]
        if len(expected) != 1:
            raise ValueError(f"SHA256SUMS does not list {name}")
        url, data = mirror_file(repo, tag, name)
        if hashlib.sha256(data).hexdigest() != expected[0]:
            raise ValueError(f"{name} does not match SHA256SUMS")
    except (urllib.error.URLError, TimeoutError, ConnectionError, http.client.IncompleteRead, ValueError) as error:
        print(f"warning: the ps2build-mirror fallback failed for {package} ({error})", flush=True)
        return None
    return url, data, version, tag


def mark_stale():
    """Tell later CI steps that a package is not the pinned one, so they do not cache the SDK under the pins.

    tools/ps2build_sdk.sh sets the same flag for an older SDK. Saved under the pins, an older package would send
    every build job that restores that cache to the official host for the pinned one, and an exact cache entry is
    never replaced."""
    if os.environ.get("GITHUB_ENV"):
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as env:
            env.write("PS2BUILD_SDK_STALE=true\n")


def install(sdk, package, toolchain):
    version = os.environ.get(f"{package.upper()}_VERSION", "latest")
    release_path = "latest" if version == "latest" else "tags/" + urllib.parse.quote(version, safe="")
    world = sdk / ("packages-llvm" if toolchain == "llvm" else "packages") / "world"
    installed = world / package
    # A pinned package an SDK cache restore already holds needs no download at all. .release is "version source",
    # source "official" or the mirror release it came from; with PS2BUILD_EXTRAS_TAG set, a copy from any other
    # mirror release (or of unrecorded source) is replaced, so re-pinning the extras release takes effect.
    extras_tag = os.environ.get("PS2BUILD_EXTRAS_TAG")
    recorded = (installed / ".release").read_text().split() if (installed / ".release").is_file() else []
    if version != "latest" and recorded[:1] == [version] \
            and (not extras_tag or recorded[1:] in (["official"], [extras_tag])) \
            and all((installed / name).is_file() for name in ("package.yaml", *(f"lib/{lib}" for lib in LIBRARIES[package]))):
        print(f"{package} {version} ({toolchain}) already installed")
        return
    source = "official"
    try:
        release = json.loads(download(f"{HOST}/{package}/releases/{release_path}", accept="application/vnd.github+json"))
        url = select_asset(release, package, toolchain)
        data = download(url)
    except (urllib.error.URLError, TimeoutError, ConnectionError, http.client.IncompleteRead) as error:
        # An outage (or GitHub's 403 rate limit) takes the same package from the ps2build-mirror release. So does
        # a pinned version GitHub has no release of (ogg and vorbis publish tags only), from the pinned mirror
        # release. Any other client error, or a missing unpinned release, is a real error.
        code = error.code if isinstance(error, urllib.error.HTTPError) else 500
        pinned_mirror = version != "latest" and (os.environ.get("PS2BUILD_EXTRAS_TAG") or os.environ.get("PS2BUILD_SDK_TAG"))
        client_error = code < 500 and code not in (403, 408, 429) and not (code == 404 and pinned_mirror)
        mirrored = None if client_error else mirror_archive(package, version, toolchain)
        if mirrored:
            print(f"warning: no official {package} {version} ({error}); using the ps2build-mirror copy", flush=True)
            url, data, mirrored_version, source = mirrored
            release = {"tag_name": mirrored_version}
            if version != "latest" and mirrored_version != version:
                mark_stale()
        # A complete package restored from the SDK cache is the one a previous run installed, so build
        # with it rather than fail; a pinned version is never substituted.
        elif version != "latest" or client_error \
                or not all((installed / name).is_file() for name in ("package.yaml", *(f"lib/{lib}" for lib in LIBRARIES[package]))):
            raise
        else:
            print(f"warning: no official {package} ({error}); keeping the installed {package} ({toolchain})", flush=True)
            return
    world.mkdir(parents=True, exist_ok=True)
    world = world.resolve()
    target = world / package
    if target.is_symlink() or (target.exists() and not target.is_dir()):
        raise ValueError(f"package destination is not a regular directory: {target}")
    # Stage and validate before replacing anything. The temporary directory and
    # any previous package retained inside it are confined to this packages root.
    scratch = Path(tempfile.mkdtemp(prefix=f".{package}-", dir=world)).resolve()
    staged, backup = scratch / "new", scratch / "previous"
    try:
        if scratch.parent != world:
            raise ValueError("package staging directory escaped the SDK packages root")
        staged.mkdir()
        unpack(data, staged, package, toolchain)
        (staged / ".release").write_text(f"{release['tag_name']} {source}\n")
        if target.exists():
            target.rename(backup)
        try:
            staged.rename(target)
        except OSError:
            if backup.exists():
                backup.rename(target)
            raise
    finally:
        if backup.exists() and not target.exists():
            print(f"could not restore previous package; preserved backup at {backup}")
        else:
            shutil.rmtree(scratch)
    print(f"installed {package} {release['tag_name']} ({toolchain}) from {url}")
    print(f"  SHA256 {hashlib.sha256(data).hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    executable = shutil.which("ps2build")
    default_sdk = os.environ.get("PS2BUILD_HOME") or os.environ.get("PS2DEV_INSTALL_DIR")
    if not default_sdk and executable:
        default_sdk = str(Path(executable).resolve().parent)
    parser.add_argument("--sdk", default=default_sdk, help="installed ps2build SDK root")
    parser.add_argument("--toolchain", choices=("gcc", "llvm", "all"),
                        default=os.environ.get("PS2BUILD_TOOLCHAIN", "gcc"))
    args = parser.parse_args()
    if not args.sdk:
        parser.error("ps2build is not on PATH; supply --sdk or install the SDK first")
    sdk = Path(args.sdk).resolve()
    if not any((sdk / name).is_file() for name in ("ps2build", "ps2build.exe")):
        parser.error(f"no ps2build executable in {sdk}")
    compilers = ("gcc", "llvm") if args.toolchain == "all" else (args.toolchain,)
    for compiler in compilers:
        for package in LIBRARIES:
            install(sdk, package, compiler)


if __name__ == "__main__":
    main()
