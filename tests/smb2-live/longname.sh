# Sourced by run.sh, after its other cases: games launched with the longest file names the menu
# lists and the lengths around the old 160-byte limit, and an image that is not there.
#
# longname.c compiles modules/iopcore/cdvdman/device-smb.c whole, with the real cdvd_config.h and the
# in-game reader of either module: smb2.c (smb2_cdvdman) or smb.c (smb_cdvdman, SMB1). It fills the
# settings block as the EE's launch does, for an image name of ISO_GAME_NAME_MAX bytes
# (include/supportbase.h), and of the lengths either side of each one the old 160-byte field cut,
# with the longest prefix the block holds and with none, then mounts and reads the image the way the
# in-game reader does: DeviceFSInit builds the path from the block and opens it, DeviceReadSectors
# reads sectors through it. A block too short for the name opens a file that does not exist, and the
# case fails. So does a read from a missing image that reports success. These cases need Samba and
# run only here, not in CI; launchname.c checks the same names without a server, in CI.
namemax=$(sed -n -E 's/^#define[[:space:]]+ISO_GAME_NAME_MAX[[:space:]]+([0-9]+).*/\1/p' "$root/include/supportbase.h")
[ -n "$namemax" ] || { echo "ISO_GAME_NAME_MAX not found in include/supportbase.h"; exit 2; }
ln_cc() { # $1 output, then the defines and sources that differ
    out=$1
    shift
    cc $san -Wall -Wno-unused-parameter -DSMB_DRIVER -DISO_GAME_NAME_MAX="$namemax" -I"$here/inc-device" -I"$here/inc-ingame" \
        -I"$root/modules/iopcore/cdvdman" -I"$root/modules/iopcore/common" "$here/longname.c" \
        "$root/modules/iopcore/cdvdman/device-smb.c" "$@" -o "$work/$out"
}
ln_cc longname "$root/modules/iopcore/cdvdman/smb2.c" "$root/modules/iopcore/cdvdman/smb2auth.c"
# smbinit's hashing, as it is built for the IOP (-fwrapv: its MD4 adds signed ints that wrap).
for f in smbauth des md4; do
    cc -O1 -fwrapv -w -I"$here/inc-ingame" -I"$root/modules/iopcore/common" -c "$root/modules/network/smbinit/$f.c" -o "$work/smbinit-$f.o"
done
ln_cc longname1 -DLONGNAME_SMB1 "$root/modules/iopcore/cdvdman/smb.c" "$work"/smbinit-*.o

longname() { # $1 format: old, plain, utf8, ul or missing; $2 prefix or none; $3 the name's length (optional)
    timeout 120 ./longname 127.0.0.1 "$port" ps2 secret PS2SMB share "$@"
}
longname1() { # SMB1 has no NTLMv2 here: an unknown user, logged on as the guest
    timeout 120 ./longname1 127.0.0.1 "$port" nobody x PS2SMB share "$@"
}
# The first lengths the old 160-byte field cut (old format from 144, plain from 156), and the lengths
# before them, with and without a prefix: $1 is the case's function, $2 its dialect.
boundaries() {
    for n in 143 144; do
        for pre in prefix none; do
            run "in-game launch ($2), old-format name of $n bytes, $pre" "$1" old "$pre" "$n"
        done
    done
    for n in 155 156; do
        for pre in prefix none; do
            run "in-game launch ($2), <name>.iso of $n bytes, $pre" "$1" plain "$pre" "$n"
        done
    done
}
write_conf mandatory ""
start_smbd
run "in-game launch (SMB2), longest old-format name (SLUS_209.46.<name>.iso), longest prefix" longname old prefix
run "in-game launch (SMB2), longest old-format name, no prefix" longname old none
run "in-game launch (SMB2), longest <name>.iso, no prefix" longname plain none
run "in-game launch (SMB2), longest <name>.iso, UTF-8 in the name, longest prefix" longname utf8 prefix
run "in-game launch (SMB2), USBExtreme game in two parts, longest prefix" longname ul prefix
run "in-game launch (SMB2), a missing image: the read fails" longname missing prefix 20
boundaries longname SMB2
# smb.c does not sign, and logs on with LM/NTLM responses.
write_conf disabled "server min protocol = NT1
   ntlm auth = yes"
start_smbd
run "in-game launch (SMB1), longest old-format name, longest prefix" longname1 old prefix
run "in-game launch (SMB1), longest old-format name, no prefix" longname1 old none
run "in-game launch (SMB1), longest <name>.iso, longest prefix" longname1 plain prefix
run "in-game launch (SMB1), USBExtreme game in two parts, longest prefix" longname1 ul prefix
run "in-game launch (SMB1), a missing image: the read fails, it does not return what its buffer held" longname1 missing prefix 20
boundaries longname1 SMB1

# A session lost in the middle of a game (#607): smb.c reconnects, logs on again (a new challenge, so
# new responses from the kept password hashes: the user here has a password, and no guest is let in),
# opens the image and the VMC again and repeats the read. The session is taken away as a server does:
# its smbd process killed (the connection closes), the share closed under it (the connection stays,
# the requests are refused), and the whole server stopped and started again.
reconnect() { # $1 the command that drops the session, $2 the one that brings the server back (or ""), then longname1's format and prefix
    drop=$1
    back=$2
    shift 2
    rc=0
    if [ -n "$back" ]; then
        LONGNAME_DROP=$drop LONGNAME_BACK=$back timeout 120 ./longname1 127.0.0.1 "$port" ps2 secret PS2SMB share "$@" >reconnect.txt 2>&1 || rc=$?
    else
        LONGNAME_DROP=$drop timeout 120 ./longname1 127.0.0.1 "$port" ps2 secret PS2SMB share "$@" >reconnect.txt 2>&1 || rc=$?
    fi
    cat reconnect.txt
    [ $rc -eq 0 ] && grep -q "smb: session reconnected" reconnect.txt
}
export conf work
write_conf disabled "server min protocol = NT1
   ntlm auth = yes
   map to guest = never
   keepalive = 1" no
start_smbd
kill_session='for p in $(smbstatus -s "$conf" -p 2>/dev/null | awk '"'"'$1 ~ /^[0-9]+$/ {print $1}'"'"'); do kill -9 "$p"; done; sleep 0.5'
run "in-game SMB1, session closed by the server: reconnects with a password, image and VMC" reconnect "$kill_session" "" plain prefix 40
run "in-game SMB1, session closed by the server, USBExtreme game in two parts" reconnect "$kill_session" "" ul none
run "in-game SMB1, session closed after idle time with keepalives" reconnect "sleep 4; $kill_session" "" plain none 40
run "in-game SMB1, share closed under the session: reconnects" reconnect 'smbcontrol -s "$conf" smbd close-share PS2SMB; sleep 0.5' "" plain none 40
# Back, the server is given the 20 s smb.c waits after a failed reconnect before it tries another.
run "in-game SMB1, server gone then back: the reads between fail, the next ones work" reconnect \
    'kill "$(cat "$work/run/smbd.pid")"; pkill -9 -f -- "smbd -s $conf" ; sleep 1' 'smbd -s "$conf" -D && sleep 21' plain none 40
refuse() {
    LONGNAME_REFUSE=1 timeout 120 ./longname1 127.0.0.1 "$port" ps2 secret PS2SMB share "$@"
}
run "in-game SMB1, a request refused on a working session: it fails, no reconnect" refuse plain none 40
