"""Exercise wiki conversion of table bookmarks and legacy source indexes."""

from pathlib import Path
import tempfile
import unittest

from bs4 import BeautifulSoup

import wiki_sync


class WikiConversionTests(unittest.TestCase):
    def test_release_table_preserves_row_headers_and_download_links(self):
        html = '''<main class="content"><h1>Downloads</h1>
<table class="full-downloads" id="how-to-pull">
<thead><tr><th scope="col">Build</th><th scope="col">Full kit (ZIP)</th><th scope="col">Standalone ELF</th></tr></thead>

<tbody><tr id="stable"><th scope="row">Standard Stable</th>
<td><a href="https://github.com/NathanNeurotic/RiptOPL/releases/latest">Latest stable release</a></td>
<td><a href="https://github.com/NathanNeurotic/RiptOPL/releases/latest/download/RIPTOPL.ELF">Standard Stable ELF</a></td></tr>
<tr><th scope="row">Standard Rolling</th><td><a href="releases.html#stable">Rolling release</a></td>
<td><code>RIPTOPL.ELF</code></td></tr></tbody></table><p>More downloads</p></main>'''
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "releases.html"
            path.write_text(html, encoding="utf-8")
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual(len(rendered.select("table")), 1)
        self.assertEqual(len(rendered.select("td")), 4)
        self.assertEqual(len(rendered.select("th")), 5)
        self.assertEqual([el.get_text() for el in rendered.select('th[scope="row"]')],
                         ["Standard Stable", "Standard Rolling"])
        self.assertEqual(rendered.select_one("td code").get_text(), "RIPTOPL.ELF")
        anchors, links = wiki_sync.anchors_and_links(result)
        self.assertTrue({"how-to-pull", "stable"} <= anchors)
        self.assertIn(wiki_sync.REPO + "/releases/latest", links)
        self.assertIn(wiki_sync.REPO + "/releases/latest/download/RIPTOPL.ELF", links)
        self.assertIn(wiki_sync.WIKI + "Releases#stable", links)
        wiki_sync.validate({"Releases": result})

    def test_lite_picker_preserves_adjacent_labels_and_descriptions(self):
        html = """<main class="content"><h2 id="riptoplite">Choose a download</h2>
<section id="lite-selector" hidden><fieldset id="lite-modular">
<legend>Optional features</legend><div class="lite-devices">
<label><input type="checkbox"><span><b>Networking</b><small>SMB and NFS.</small></span></label>
<label><input type="checkbox"><span><b>i.LINK / FireWire</b><small>IEEE 1394.</small></span></label>
</div></fieldset><fieldset id="lite-single" hidden><div class="lite-devices">
<label><input type="radio"><span><b>Networking (game loading)</b><small>SMB, NFS, UDPFS.</small></span></label>
</div></fieldset></section></main>"""
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "releases.html"
            path.write_text(html, encoding="utf-8")
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual([el.get_text() for el in rendered.select("strong")],
                         ["Networking", "i.LINK / FireWire", "Networking (game loading)"])
        self.assertIn("SMB, NFS, UDPFS.", rendered.get_text())
        self.assertNotIn("**", rendered.get_text())
        for anchor in ("riptoplite", "lite-selector", "lite-modular", "lite-single"):
            self.assertIn(anchor, wiki_sync.anchors_and_links(result)[0])

    def test_video_preserves_download_fallback_without_synthesizing_poster_text(self):
        html = '''<main class="content"><h1>Preview</h1>
<video controls poster="assets/ui/menu.png"><source src="assets/ui/menu.mp4" type="video/mp4">
<a href="assets/ui/menu.mp4">Download the walkthrough</a>.</video></main>'''
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "index.html"
            path.write_text(html)
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual(rendered.get_text().strip(), "Preview\nDownload the walkthrough.")
        self.assertEqual(rendered.select_one("a[href]")["href"], wiki_sync.SITE + "assets/ui/menu.mp4")
        self.assertIsNone(rendered.select_one("img"))

    def test_table_row_and_cell_bookmarks_preserve_table_and_code(self):
        html = '''<main class="content"><h1>Directory</h1>
<table id="directory"><thead><tr><th>Project</th><th>Example</th></tr></thead>
<tbody><tr id="catalog-a"><td>A</td><td id="example"><code>a|b</code></td></tr>
<tr><td>B</td><td>Two</td></tr></tbody></table><pre>sample &lt;code&gt;</pre></main>'''
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "directory.html"
            path.write_text(html)
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual(len(rendered.select("table")), 1)
        self.assertEqual(len(rendered.select("td")), 4)
        self.assertEqual(rendered.select_one("code").get_text(), "a|b")
        self.assertEqual(rendered.select_one("pre").get_text().strip(), "sample <code>")
        for anchor in ("directory", "catalog-a", "example"):
            self.assertIn(anchor, wiki_sync.anchors_and_links(result)[0])

    def test_code_example_inside_table_cell_keeps_table_and_lines(self):
        html = '''<main class="content"><h1>Troubleshooting</h1>
<table><thead><tr><th>Problem</th><th>Fix</th></tr></thead>
<tbody><tr><td>Freeze</td><td>In smb.conf set
<pre>keepalive = 0
a|b &lt;x&gt; *em* `c` [l](u) ~~s~~ \\</pre>
and restart Samba.</td></tr>
<tr><td>Other</td><td>Two</td></tr></tbody></table></main>'''
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "smb.html"
            path.write_text(html)
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual(len(rendered.select("table")), 1)
        self.assertEqual(len(rendered.select("td")), 4)
        self.assertEqual(rendered.select_one("td pre").get_text(), "keepalive = 0\na|b <x> *em* `c` [l](u) ~~s~~ \\")

    def test_row_headers_become_bold_cells(self):
        html = '''<main class="content"><table id="how-to-pull"><thead><tr><th scope="col">Build</th>
<th scope="col">ELF</th></tr></thead><tbody><tr><th scope="row">Standard Stable</th><td>A</td></tr>
<tr><th scope="row">Standard Rolling</th><td>B</td></tr></tbody></table></main>'''
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "releases.html"
            path.write_text(html)
            result = wiki_sync.convert_site(path, "abc123")
        rendered = BeautifulSoup(wiki_sync.MD.render(result), "html.parser")
        self.assertEqual([el.get_text() for el in rendered.select("th")], ["Build", "ELF"])
        self.assertEqual([el.get_text() for el in rendered.select("td strong")], ["Standard Stable", "Standard Rolling"])
        self.assertEqual(len(rendered.select("td")), 4)

    def test_source_index_keeps_duplicate_headings_and_explicit_bookmarks(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp)
            (source / "README.md").write_text('# Original\n\n## Setup\n\n## Setup\n\n<a name="old-link"></a>\n')
            result = wiki_sync.reference_index("README.md", "Repository-Guide", "Guide", source, "abc123")
        anchors, links = wiki_sync.anchors_and_links(result)
        self.assertTrue({"original", "setup", "setup-1", "old-link"} <= anchors)
        self.assertIn(wiki_sync.WIKI + "Documentation-Index", links)
        self.assertTrue(any("/blob/abc123/README.md#setup-1" in link for link in links))


    def test_link_followed_by_closing_paren_keeps_the_paren_outside_the_url(self):
        line = "See ([Guide](GUIDE.md)), then [Other](a_(b).md), [Two](a_(b)_(c).md) and [Lead]((guide).md)."
        urls = [link[3] for link in wiki_sync.find_links(line)]
        self.assertEqual(urls, ["GUIDE.md", "a_(b).md", "a_(b)_(c).md", "(guide).md"])

    def test_nested_and_escaped_parens_resolve_to_the_intended_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "DOC.md"
            doc.write_text("[Nested](a_(b_(c)).md), [Escaped](a\\).md), [Ext](https://example.com/x\\)y) "
                           "and [Guide](GUIDE.md).\n", encoding="utf-8")
            out = wiki_sync.convert_doc(doc, "docs/DOC.md", "abc123")
        urls = [link[3] for link in wiki_sync.find_links(out)]
        self.assertEqual(urls, [wiki_sync.REPO + "/blob/abc123/docs/a_%28b_%28c%29%29.md",
                                wiki_sync.REPO + "/blob/abc123/docs/a%29.md",
                                "https://example.com/x\\)y",
                                wiki_sync.REPO + "/blob/abc123/docs/GUIDE.md"])
        self.assertIn("[Nested](", out)
        self.assertIn("[Escaped](", out)
        wiki_sync.validate({"Page": out})

    def test_paren_edge_cases_keep_text_and_link_end(self):
        # Spaces make these plain text in Markdown, at either nesting level; a non-ASCII
        # space is allowed in a destination, so that one is still a link.
        line = "[A](a_(b c).md) [B](a_(b_(c d)).md) [N](a_(b c).md)"
        self.assertEqual([link[3] for link in wiki_sync.find_links(line)], ["a_(b c).md"])
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "DOC.md"
            doc.write_text("[A](a_(b c).md) and [B](a_(b_(c d)).md)\n\n[Q](GUIDE.md?q=\\)) end.\n",
                           encoding="utf-8")
            out = wiki_sync.convert_doc(doc, "docs/DOC.md", "abc123")
        self.assertIn("[A](a_(b c).md) and [B](a_(b_(c d)).md)", out)
        self.assertIn("[Q](" + wiki_sync.REPO + "/blob/abc123/docs/GUIDE.md?q=\\)) end.", out)

    def test_backslash_edge_cases_keep_text_and_link_end(self):
        # A backslash before a space is literal and the space ends the destination, so that is
        # plain text; an escaped backslash before "(" must stay escaped after the rewrite.
        self.assertEqual([link[3] for link in wiki_sync.find_links("[x](foo\\ bar.md)")], [])
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "DOC.md"
            doc.write_text("[x](foo\\ bar.md) and [Q](GUIDE.md?q=\\\\(a)) end.\n", encoding="utf-8")
            out = wiki_sync.convert_doc(doc, "docs/DOC.md", "abc123")
        self.assertIn("[x](foo\\ bar.md)", out)
        self.assertIn("[Q](" + wiki_sync.REPO + "/blob/abc123/docs/GUIDE.md?q=\\\\\\(a\\)) end.", out)

    def test_parser_matches_markdown_it_for_escapes_entities_and_spaces(self):
        # The destination is read by markdown-it's parser: an escaped "[" is plain text,
        # entities decode before the path resolves, a non-breaking space is part of the path,
        # and a rewritten destination reads back to exactly the rewritten URL.
        with tempfile.TemporaryDirectory() as tmp:
            doc = Path(tmp) / "DOC.md"
            doc.write_text("\\[x](a_(b_(c)).md) [E](Foo&amp;Bar.md) [N](Guide\u00a0name.md) "
                           "[Q](GUIDE.md?x=\\&amp;) end.\n", encoding="utf-8")
            out = wiki_sync.convert_doc(doc, "docs/DOC.md", "abc123")
        self.assertTrue(out.startswith("\\[x](a_(b_(c)).md) "))
        blob = wiki_sync.REPO + "/blob/abc123/docs/"
        self.assertEqual([link[4] for link in wiki_sync.find_links(out)],
                         [blob + "Foo%26Bar.md", blob + "Guide%C2%A0name.md", blob + "GUIDE.md?x=&amp;"])

    def test_every_published_doc_converts_without_changing_visible_text(self):
        # PR CI never runs Publish Wiki, so convert every mapped document here; a
        # conversion that changes visible text raises, as it does on publish.
        root = Path(__file__).resolve().parents[2]
        pages = {}
        for origin, (page, title) in wiki_sync.DOCS.items():
            with self.subTest(origin=origin):
                pages[page] = (wiki_sync.reference_index(origin, page, title, root, "abc123")
                               if page in wiki_sync.REFERENCE_GUIDES
                               else wiki_sync.convert_doc(root / origin, origin, "abc123"))
        # A link the converter fails to rewrite stays a bare relative path and fails here, in PR
        # CI, instead of in Publish Wiki after merge. Website pages are built from the gh-pages
        # checkout, which PR CI does not have, so they count as existing with unchecked anchors.
        stubs = set(wiki_sync.SITE_MAP.values()) | {"Home", "_Sidebar", "_Footer", "Wiki-Maintenance"}
        wiki_sync.validate(pages, stubs)

    def test_validate_rejects_a_link_the_converter_left_relative(self):
        with self.assertRaisesRegex(ValueError, "missing wiki page"):
            wiki_sync.validate({"Page": "[Broken](a_(b_(c)).md)\n"})

if __name__ == "__main__":
    unittest.main()
