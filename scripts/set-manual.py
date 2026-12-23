"""Puts the printed manual into the app: python scripts/set-manual.py <User-Manual.pdf>

Copies the PDF to src/DcsVr.App/ui/manual/User-Manual.pdf and writes pages.json next to it: the version on the cover and the
page of every numbered section, read from the PDF's bookmarks. Run it for each release that has a new manual.
Needs pypdfium2."""
import json, pathlib, re, shutil, sys
import pypdfium2 as pdfium

source = pathlib.Path(sys.argv[1])
target = pathlib.Path(__file__).resolve().parent.parent / 'src/DcsVr.App/ui/manual'
document = pdfium.PdfDocument(source)
version = re.search(r'\d+\.\d+\.\d+', document.get_metadata_value('Title'))
if not version:
    sys.exit('No version in the title of the PDF.')
sections = {}
for item in document.get_toc():
    dest = item.get_dest() if hasattr(item, 'get_dest') else None
    index = dest.get_index() if dest else getattr(item, 'page_index', None)
    title = item.get_title() if hasattr(item, 'get_title') else item.title
    number = re.match(r'(\d+\.\d+)\s', title)
    if number and index is not None:
        sections.setdefault(number[1], index + 1)
if len(sections) < 20:
    sys.exit(f'Only {len(sections)} numbered sections in the bookmarks.')
target.mkdir(exist_ok=True)
shutil.copyfile(source, target / 'User-Manual.pdf')
(target / 'pages.json').write_text(json.dumps({'version': version[0], 'pages': len(document), 'sections': sections}, indent=1) + '\n', encoding='utf-8', newline='\n')
print(version[0], len(document), 'pages,', len(sections), 'sections')
