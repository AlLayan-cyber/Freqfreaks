#!/usr/bin/env python3
"""Assemble the FreqFreaks website, in every language, into one folder ready for any static host.

    python3 site/build.py [out-dir] [--base-url https://example.org/path/]

templates/_layout.html wraps each page template in templates/; {{key}} is a text from
i18n/<lang>.txt, {{@name}} is filled in by this script, [[ctl image key]] is a control card.
Russian sits at the root, every other language in its own folder (/en/, /es/ ...).
The build fails on a text missing in any language, a placeholder left unfilled,
or a local link or #anchor that points nowhere.
"""
import argparse, datetime, html, html.parser, json, pathlib, re, shutil, sys

SITE = pathlib.Path(__file__).resolve().parent
ROOT = SITE.parent

# code, folder, <html lang>, og:locale — the first is the source language and sits at the root.
LANGS = [
    ("ru", "", "ru", "ru_RU"),
    ("en", "en/", "en", "en_US"),
    ("es", "es/", "es", "es_ES"),
    ("pt", "pt/", "pt-BR", "pt_BR"),
    ("de", "de/", "de", "de_DE"),
    ("fr", "fr/", "fr", "fr_FR"),
]
DEFAULT_FOR_WORLD = "en"   # hreflang x-default
PLAIN_KEY = re.compile(r"(\.title|\.desc|\.alt|\.aria|_aria|_alt)$|^(meta|js|lang)\.")


def load_texts(path):
    texts, key, lines = {}, None, []
    for raw in path.read_text(encoding="utf-8").splitlines():
        if raw.startswith("##"):
            continue
        m = re.match(r"^@([\w.\-]+)\s*$", raw)
        if m:
            if key:
                texts[key] = "\n".join(lines).strip()
            key, lines = m.group(1), []
            if key in texts:
                sys.exit(f"{path.name}: @{key} twice")
        elif key:
            lines.append(raw)
        elif raw.strip():
            sys.exit(f"{path.name}: text before the first @key: {raw!r}")
    if key:
        texts[key] = "\n".join(lines).strip()
    return texts


def expand_macros(tpl):
    def card(m):
        wide, img, key = m.group(1) == "ctlw", m.group(2), m.group(3)
        cls = "ctl wide" if wide else "ctl"
        return (f'  <div class="{cls}"><div class="pic"><img src="{{{{@root}}}}img/ui/{img}.png" '
                f'alt="{{{{g.c.{key}.t|plain}}}}" loading="lazy"></div>'
                f'<div><b>{{{{g.c.{key}.t}}}}</b>{{{{g.c.{key}.d}}}}</div></div>')
    return re.sub(r"\[\[(ctlw?) ([\w-]+) (\w+)\]\]", card, tpl)


class Refs(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids, self.links = set(), []

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if "id" in a:
            self.ids.add(a["id"])
        if tag == "link" and a.get("rel") in ("alternate", "canonical"):
            return
        for key in ("href", "src"):
            if a.get(key):
                self.links.append(a[key])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default=str(SITE / "_build"))
    ap.add_argument("--base-url", default="", help="public URL of the site, for sitemap, hreflang and social previews")
    args = ap.parse_args()
    out = pathlib.Path(args.out).resolve()
    base = args.base_url.rstrip("/") + "/" if args.base_url else ""

    version = re.search(r"project\s*\(\s*FreqFreaks\s+VERSION\s+([\d.]+)", (ROOT / "CMakeLists.txt").read_text()).group(1)
    layout = (SITE / "templates/_layout.html").read_text(encoding="utf-8")
    pages = sorted(p.stem for p in (SITE / "templates").glob("*.html") if not p.name.startswith("_"))
    templates = {p: expand_macros((SITE / "templates" / f"{p}.html").read_text(encoding="utf-8")) for p in pages}

    # Every language has exactly the source language's texts.
    texts = {code: load_texts(SITE / "i18n" / f"{code}.txt") for code, *_ in LANGS}
    source = LANGS[0][0]
    problems = []
    for code, t in texts.items():
        missing = sorted(set(texts[source]) - set(t))
        extra = sorted(set(t) - set(texts[source]))
        if missing:
            problems.append(f"{code}.txt: missing {', '.join(missing)}")
        if extra:
            problems.append(f"{code}.txt: unknown {', '.join(extra)}")
        for k, v in t.items():
            if not v:
                problems.append(f"{code}.txt: @{k} is empty")
            if PLAIN_KEY.search(k) and not k.startswith("js.") and ('"' in v or "<" in v):
                problems.append(f"{code}.txt: @{k} must be plain text (no quotes or tags)")
    used = set(re.findall(r"\{\{([\w.\-]+)(?:\|plain)?\}\}", layout + "".join(templates.values())))
    for p in pages:
        for k in (f"meta.{p}.title", f"meta.{p}.desc"):
            used.add(k)
    for k in sorted(used - set(texts[source])):
        problems.append(f"templates use {{{{{k}}}}}, which ru.txt does not have")
    if problems:
        sys.exit("Texts:\n  " + "\n  ".join(problems))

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

    def page_url(folder, page):
        return folder + ("" if page == "index" else f"{page}.html") if base else folder + f"{page}.html"

    written = []
    for code, folder, htmllang, locale in LANGS:
        t = texts[code]
        depth_root = "../" * folder.count("/")
        for page in pages:
            # The 404 page is served from any depth, so it needs absolute paths.
            root = base if (page == "404" and base) else depth_root
            body = templates[page]

            def tr(m):
                v = t[m.group(1)]
                return re.sub(r"<[^>]+>", "", v) if m.group(2) else v
            doc = layout.replace("{{@body}}", body)
            doc = re.sub(r"\{\{([\w.\-]+)(\|plain)?\}\}", tr, doc)

            menu, alternates, langs_js = [], [], {}
            for c2, f2, hl2, _ in LANGS:
                href = root + f2 + f"{page}.html" if page != "404" else root + f2 + "index.html"
                here = ' aria-current="true"' if c2 == code else ""
                menu.append(f'<li><a href="{href}" hreflang="{hl2}" lang="{hl2}" data-lang="{c2}"{here}>{texts[c2]["lang.name"]}</a></li>')
                if page != "404":
                    absu = (base + page_url(f2, page)) if base else href
                    alternates.append(f'<link rel="alternate" hreflang="{hl2}" href="{absu}">')
                    if c2 == DEFAULT_FOR_WORLD:
                        alternates.append(f'<link rel="alternate" hreflang="x-default" href="{absu}">')
                langs_js[c2] = {"name": texts[c2]["lang.name"], "suggest": texts[c2]["lang.suggest"],
                                "switch": texts[c2]["lang.switch"], "stay": texts[c2]["lang.stay"],
                                "href": href, "html": hl2}
            if base and page != "404":
                canon = base + page_url(folder, page)
                alternates.insert(0, f'<link rel="canonical" href="{canon}">\n<meta property="og:url" content="{canon}">')
            jsdata = json.dumps({"lang": code, "root": root,
                                 "t": {k[3:]: v for k, v in t.items() if k.startswith("js.")},
                                 "langs": langs_js}, ensure_ascii=False).replace("</", "<\\/")
            if page == "404":
                alternates.append('<meta name="robots" content="noindex">')

            fill = {
                "htmllang": htmllang, "oglocale": locale, "lang": code, "langcode": code.upper(),
                "title": html.escape(t[f"meta.{page}.title"]), "desc": html.escape(t[f"meta.{page}.desc"]),
                "alternates": "\n".join(alternates), "langmenu": "".join(menu), "jsdata": jsdata,
                "version": version, "root": root,
            }
            doc = re.sub(r"\{\{@(\w+)\}\}", lambda m: fill[m.group(1)], doc)
            if base:
                doc = doc.replace(f'content="{root}img/', f'content="{base}img/')
            left = re.findall(r"\{\{[^}]*\}\}|\[\[[^\]]*\]\]", doc)
            if left:
                sys.exit(f"{folder}{page}.html: unfilled {left[:5]}")
            target = out / folder / f"{page}.html"
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(doc, encoding="utf-8")
            written.append(target)

    # Every local link must lead to a file, and every #anchor to an id.
    parsed = {}
    for f in written:
        p = Refs()
        p.feed(f.read_text(encoding="utf-8"))
        parsed[f.resolve()] = p
    errors = []
    for f, p in parsed.items():
        for link in p.links:
            if re.match(r"^(https?:|mailto:|data:)", link) and not (base and link.startswith(base)):
                continue
            local = link[len(base):] if base and link.startswith(base) else link
            path, _, frag = local.partition("#")
            if base and link.startswith(base):
                target = (out / path).resolve() if path else f
            else:
                target = (f.parent / path).resolve() if path else f
            if target.is_dir():
                target = target / "index.html"
            if not target.exists():
                errors.append(f"{f.relative_to(out)}: {link} — no such file")
            elif frag and target in parsed and frag not in parsed[target].ids:
                errors.append(f"{f.relative_to(out)}: {link} — no such anchor")
    if errors:
        sys.exit("Broken links:\n  " + "\n  ".join(errors))

    if base:
        today = datetime.date.today().isoformat()
        urls = "".join(f"  <url><loc>{base}{page_url(folder, p)}</loc><lastmod>{today}</lastmod></url>\n"
                       for _, folder, *_ in LANGS for p in pages if p != "404")
        (out / "sitemap.xml").write_text(f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n{urls}</urlset>\n')
        (out / "robots.txt").write_text(f"User-agent: *\nAllow: /\nSitemap: {base}sitemap.xml\n")

    print(f"Site v{version}: {len(pages)} pages × {len(LANGS)} languages = {len(written)} files in {out}")


if __name__ == "__main__":
    main()
