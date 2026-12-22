"""Build the offline API reference from the repository root."""
from pathlib import Path
import re
import subprocess
from urllib.parse import unquote

Path('out/docs').mkdir(parents=True, exist_ok=True)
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
for page, html in pages.items():
    for link in re.findall(r'(?:href|src)="([^"]+)"', html):
        if ":" in link:
            continue
        name, _, anchor = unquote(link).partition("#")
        if name and not (site / name).is_file():
            raise SystemExit(f"{page} links to missing file {link}")
        if anchor and name in ("", *pages) and f'"{anchor}"' not in pages[name or page]:
            raise SystemExit(f"{page} links to missing anchor {link}")
print(f"Verified {len(functions)} exports and local links in {len(pages)} pages.")
