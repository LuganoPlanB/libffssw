"""Build the offline API reference from the repository root."""
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET
from urllib.parse import unquote

repo = "https://github.com/LuganoPlanB/libffssw"
layout = Path("out/docs/layout.xml")
layout.parent.mkdir(parents=True, exist_ok=True)
# Keep Doxygen's native layout, including sections added in later versions.
subprocess.run(["doxygen", "-l", str(layout)], check=True)
tree = ET.parse(layout)
menu = tree.find("navindex")
labels = {"mainpage": "Getting started", "pages": "Guides", "topics": "API reference"}
for tab in menu:
    if tab.get("type") in labels:
        tab.set("title", labels[tab.get("type")])
menu.find("tab[@type='pages']").set("intro", "Choose a guide for your search.")
menu.find("tab[@type='topics']").set("intro", "Browse the C functions by task.")
ET.SubElement(menu, "tab", type="user", title="GitHub", url=repo)
tree.write(layout, encoding="utf-8", xml_declaration=True)
subprocess.run(["doxygen", "Doxyfile"], check=True)
site = Path("out/docs/html")

# Keep the generated search panel code and its license intact. Omit the
# generator's two redundant class descriptions from the distributed JS.
script = site / "search/search.js"
js = script.read_text(encoding="utf-8")
js = re.sub(r"^/\* A class handling [^\n]*search panel\.", "/* Search panel.", js, flags=re.M)
js = re.sub(r"^// The class that handles [^\n]*search results page\.", "// Search results.", js, flags=re.M)
script.write_text(js, encoding="utf-8")

# Doxygen 1.17 emits alphabet shortcuts without destinations for short lists.
pages = {}
for path in site.glob("*.html"):
    html = path.read_text(encoding="utf-8")
    if 'class="qindex"' in html and 'id="index_' not in html:
        html = re.sub(r'^<div class="qindex">.*</div>$', "", html, flags=re.M)
        path.write_text(html, encoding="utf-8")
    pages[path.name] = html

groups = "\n".join(html for name, html in pages.items() if name.startswith("group__"))
exports = Path("docs/abi-exports.txt").read_text().splitlines()
functions = [name for name in exports if name.startswith("ffssw_")]
for name in functions:
    if name + "()" not in groups:
        raise SystemExit(f"Undocumented export {name}")
if not functions or "wmain" not in pages["index.html"]:
    raise SystemExit("Missing ABI manifest or C example")
if repo not in (site / "menudata.js").read_text(encoding="utf-8"):
    raise SystemExit("Missing GitHub menu entry")
for page, html in pages.items():
    if page != "doxygen_crawl.html":
        footer = html.partition('<footer class="project-footer">')[2]
        for item in ("Denis Roio, Plan-B foundation", "GPL-3.0-or-later", f'href="{repo}"'):
            if item not in footer:
                raise SystemExit(f"{page} has an incomplete footer")
    for link in re.findall(r'(?:href|src)="([^"]+)"', html):
        if ":" in link:
            continue
        name, _, anchor = unquote(link).partition("#")
        if name and not (site / name).is_file():
            raise SystemExit(f"{page} links to missing file {link}")
        if anchor and name in ("", *pages) and f'"{anchor}"' not in pages[name or page]:
            raise SystemExit(f"{page} links to missing anchor {link}")
print(f"Verified {len(functions)} exports and local links in {len(pages)} pages.")
