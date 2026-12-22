"""Downloads retry outages only, and a token never leaves the host it is meant for."""
import importlib.util
import os
from pathlib import Path
import unittest
from unittest.mock import MagicMock, patch


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("download", ROOT / "tools/download.py")
downloads = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(downloads)


class DownloadTests(unittest.TestCase):
    def test_incomplete_http_body_is_discarded_and_retried(self):
        import http.client
        partial, complete = MagicMock(), MagicMock()
        partial.__enter__.return_value = partial
        complete.__enter__.return_value = complete
        partial.read.side_effect = http.client.IncompleteRead(b"partial archive", 121192)
        complete.read.return_value = b"complete archive"
        with patch.object(downloads.urllib.request, "urlopen", side_effect=[partial, complete]) as opened, patch.object(downloads.time, "sleep") as sleep:
            self.assertEqual(downloads.download("https://example.com/package.zip"), b"complete archive")
        self.assertEqual(opened.call_count, 2)
        partial.__exit__.assert_called_once()
        complete.__exit__.assert_called_once()
        sleep.assert_called_once_with(1)

    def test_persistent_incomplete_http_body_stops_after_five_attempts(self):
        import http.client
        response = MagicMock()
        response.__enter__.return_value = response
        response.read.side_effect = http.client.IncompleteRead(b"partial", 100)
        with patch.object(downloads.urllib.request, "urlopen", return_value=response) as opened, patch.object(downloads.time, "sleep") as sleep:
            with self.assertRaises(http.client.IncompleteRead):
                downloads.download("https://example.com/package.zip")
        self.assertEqual(opened.call_count, 5)
        self.assertEqual([call.args[0] for call in sleep.call_args_list], [1, 2, 4, 8])

    def test_timeout_during_response_read_retries_from_a_new_request(self):
        response = MagicMock()
        response.__enter__.return_value = response
        response.read.side_effect = [TimeoutError("partial response"), b"complete archive"]
        with patch.object(downloads.urllib.request, "urlopen", return_value=response) as opened, patch.object(downloads.time, "sleep") as sleep:
            self.assertEqual(downloads.download("https://example.com/package.zip"), b"complete archive")
        self.assertEqual(opened.call_count, 2)
        sleep.assert_called_once_with(1)

    def test_transient_http_errors_retry_but_missing_release_does_not(self):
        response = MagicMock()
        response.__enter__.return_value = response
        response.read.return_value = b"metadata"
        for status in (429, 503, 521, 404):
            error = downloads.urllib.error.HTTPError("https://example.com/release", status, "failed", None, None)
            with patch.object(downloads.urllib.request, "urlopen", side_effect=[error, response]) as opened, patch.object(downloads.time, "sleep") as sleep:
                if status == 404:
                    with self.assertRaises(downloads.urllib.error.HTTPError):
                        downloads.download("https://example.com/release")
                    self.assertEqual(opened.call_count, 1)
                    sleep.assert_not_called()
                else:
                    self.assertEqual(downloads.download("https://example.com/release"), b"metadata")
                    self.assertEqual(opened.call_count, 2)
                    sleep.assert_called_once_with(1)

    def test_persistent_timeout_stops_after_five_attempts(self):
        with patch.object(downloads.urllib.request, "urlopen", side_effect=TimeoutError("offline")) as opened, patch.object(downloads.time, "sleep") as sleep:
            with self.assertRaises(TimeoutError):
                downloads.download("https://example.com/release")
        self.assertEqual(opened.call_count, 5)
        self.assertEqual([call.args[0] for call in sleep.call_args_list], [1, 2, 4, 8])

    def test_a_token_is_not_sent_on_to_a_redirect(self):
        import http.server
        import threading
        seen = {}

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                seen[self.path] = self.headers.get("Authorization")
                if self.path == "/asset":
                    self.send_response(302)
                    self.send_header("Location", "/storage")
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Length", "4")
                self.end_headers()
                self.wfile.write(b"data")

        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with patch.dict(os.environ, {"NO_PROXY": "127.0.0.1", "no_proxy": "127.0.0.1"}):
                got = downloads.download(f"http://127.0.0.1:{server.server_port}/asset", "sekrit")
        finally:
            server.shutdown()
        self.assertEqual(got, b"data")
        self.assertEqual(seen, {"/asset": "Bearer sekrit", "/storage": None})

    def test_token_download_refuses_a_redirect_from_https_to_http(self):
        handler = downloads.NoDowngradeRedirects()
        request = downloads.urllib.request.Request("https://api.github.com/repos/o/r/releases/assets/1")
        with self.assertRaises(downloads.urllib.error.HTTPError):
            handler.redirect_request(request, None, 302, "Found", {}, "http://storage.example/asset")
        followed = handler.redirect_request(request, None, 302, "Found", {}, "https://storage.example/asset")
        self.assertEqual(followed.full_url, "https://storage.example/asset")


if __name__ == "__main__":
    unittest.main()
