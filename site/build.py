#!/usr/bin/env python3
"""Assemble the FreqFreaks website into one folder ready for any static host.

    python3 site/build.py [out-dir] [--base-url https://example.org/path/]

Puts the shared header and footer into every page, stamps the version from
CMakeLists.txt, copies the screenshots, control pictures and the PDF manual
from docs/, and fails if any local link or #anchor points nowhere.
"""
import argparse, html.parser, pathlib, re, shutil, sys, datetime

SITE = pathlib.Path(__file__).resolve().parent
ROOT = SITE.parent


class Refs(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids, self.links = set(), []

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if "id" in a:
            self.ids.add(a["id"])
        for key in ("href", "src"):
            if a.get(key):
                self.links.append(a[key])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default=str(SITE / "_build"))
    ap.add_argument("--base-url", default="", help="public URL of the site, for sitemap and social previews")
    args = ap.parse_args()
    out = pathlib.Path(args.out).resolve()
    base = args.base_url.rstrip("/") + "/" if args.base_url else ""

    version = re.search(r"project\s*\(\s*FreqFreaks\s+VERSION\s+([\d.]+)", (ROOT / "CMakeLists.txt").read_text()).group(1)
    header = (SITE / "partials/header.html").read_text(encoding="utf-8")
    footer = (SITE / "partials/footer.html").read_text(encoding="utf-8")

    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    shutil.copytree(SITE / "assets", out / "assets")
    (out / "img/screens").mkdir(parents=True)
    for png in (ROOT / "docs/screenshots").glob("*.png"):
        shutil.copy2(png, out / "img/screens" / png.name)
    shutil.copytree(ROOT / "docs/manual/img", out / "img/ui")
    (out / "files").mkdir()
    shutil.copy2(ROOT / "docs/FreqFreaks-manual-ru.pdf", out / "files/FreqFreaks-manual-ru.pdf")
    (out / ".nojekyll").write_text("")

    pages = sorted(p.name for p in SITE.glob("*.html"))
    for name in pages:
        text = (SITE / name).read_text(encoding="utf-8")
        head = header.replace(f'<a href="{name}">', f'<a href="{name}" aria-current="page">')
        text = text.replace("<!-- @header -->", head).replace("<!-- @footer -->", footer)
        text = text.replace("__VERSION__", version)
        if base:
            text = text.replace('content="img/', f'content="{base}img/')
            canon = base + ("" if name == "index.html" else name)
            text = text.replace("</head>", f'<link rel="canonical" href="{canon}">\n<meta property="og:url" content="{canon}">\n</head>', 1)
        if "<!-- @" in text or "__VERSION__" in text:
            sys.exit(f"{name}: unfilled placeholder")
        (out / name).write_text(text, encoding="utf-8")

    # Every local link must lead to a file, and every #anchor to an id.
    parsed = {}
    for name in pages:
        p = Refs()
        p.feed((out / name).read_text(encoding="utf-8"))
        parsed[name] = p
    errors = []
    for name, p in parsed.items():
        for link in p.links:
            if re.match(r"^(https?:|mailto:|data:)", link):
                continue
            path, _, frag = link.partition("#")
            target = path or name
            if not (out / target).exists():
                errors.append(f"{name}: {link} — no such file")
            elif frag and target in parsed and frag not in parsed[target].ids:
                errors.append(f"{name}: {link} — no such anchor")
    if errors:
        sys.exit("Broken links:\n  " + "\n  ".join(errors))

    if base:
        today = datetime.date.today().isoformat()
        urls = "".join(f"  <url><loc>{base}{'' if n == 'index.html' else n}</loc><lastmod>{today}</lastmod></url>\n"
                       for n in pages if n != "404.html")
        (out / "sitemap.xml").write_text(f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n{urls}</urlset>\n')
        (out / "robots.txt").write_text(f"User-agent: *\nAllow: /\nSitemap: {base}sitemap.xml\n")

    print(f"Site v{version}: {len(pages)} pages in {out}")


if __name__ == "__main__":
    main()
