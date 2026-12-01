"""Generate 400 controlled DOCX inputs; these are NOT Word-verified references.

Usage: python tools/fidelity/expand_word_corpus.py --out out/slice-0621/expanded
Only Python's standard library is needed. --check validates an existing corpus.
ZIP entry order, timestamps, XML, image data and manifests are deterministic.
The flat output directory can be passed directly to word-reference.ps1 -Corpus.
"""
import argparse
from collections import Counter
from functools import cache
import hashlib
from io import BytesIO
import json
from pathlib import Path
import posixpath
import struct
import zlib
from xml.etree import ElementTree as ET
from xml.sax.saxutils import escape
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from table_pagination_fixtures import paragraph

VERSION = 1
W = 'http://schemas.openxmlformats.org/wordprocessingml/2006/main'
R = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
PKG = 'http://schemas.openxmlformats.org/package/2006/relationships'
CT = 'http://schemas.openxmlformats.org/package/2006/content-types'
FAMILIES = {
    'split-allowed': 'Tall rows allowed to fragment, with unequal cell text lengths.',
    'split-forbidden': 'Rows kept together near a page boundary.',
    'split-mixed': 'Alternating split permissions within one table.',
    'split-oversize': 'A non-splitting row taller than a page; Word fallback behavior.',
    'headers-prefix': 'One to three leading repeated header rows across many body rows.',
    'headers-split': 'Repeated header prefix followed by fragmentable long rows.',
    'headers-merged': 'Horizontally merged repeated header over unequal columns.',
    'headers-height': 'Repeated headers with exact/minimum heights and cell insets.',
    'float-square': 'Square wrapping with varying side and horizontal offset.',
    'float-tight': 'Tight wrapping with an explicit nonrectangular wrap polygon.',
    'float-through': 'Through wrapping with a nonrectangular wrap polygon.',
    'float-top-bottom': 'Top/bottom wrapping amid paragraphs with keep rules.',
    'float-overlay': 'No wrapping, in front of or behind document text.',
    'float-table': 'Square floating image followed by a repeated-header table.',
    'preserve-properties': 'Core/custom properties, settings and theme package parts.',
    'preserve-custom-xml': 'Custom XML data, item properties and their relationships.',
    'preserve-content-control': 'Content control with visible text and custom XML part.',
    'preserve-revisions': 'Tracked text plus unsupported paragraph/format revisions.',
    'preserve-math': 'Office Math object alongside ordinary visible text.',
    'preserve-bookmarks-fields': 'Bookmark, hyperlink and PAGE field with preserved parts.',
}
GEOMETRIES = (
    (7200, 7200, 600, 600, 600, 600, 1),
    (11906, 16838, 1080, 1440, 720, 1080, 1),
    (15840, 12240, 720, 1080, 720, 1080, 1),
    (12240, 15840, 720, 720, 1080, 720, 2),
)
THEME_FIXTURE = Path(__file__).resolve().parents[2] / 'tests/fixtures/python-docx-basic.docx'


@cache
def theme_bytes():
    # Reuse the checked-in interoperability fixture's complete Office theme.
    with ZipFile(THEME_FIXTURE) as package:
        return package.read('word/theme/theme1.xml')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def xml(text):
    return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>' + text).encode('utf-8')


def relationships(entries):
    return xml(f'<Relationships xmlns="{PKG}">' + ''.join(
        f'<Relationship Id="{key}" Type="{kind}" Target="{target}"/>'
        for key, kind, target in entries) + '</Relationships>')


def png(variant):
    # A real small RGB image with visible bands and an asymmetric shape, no Pillow.
    width, height = 96, 64
    rows = []
    for y in range(height):
        rows.append(b'\0' + bytes(channel for x in range(width) for channel in
            ((30, 80 + variant * 20, 180) if x < 24 + y // 2 else
             (220, 70, 40) if y < 32 else (240, 220, 130))))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b''))


def prose(label, words, variant):
    vocab = ('alpha bravo charlie delta evidence layout paragraph document review table '
             'boundary measured result wrapping header').split()
    text = label + ' ' + ' '.join(vocab[(i * 7 + variant) % len(vocab)] for i in range(words))
    return paragraph(text)


def body_paragraph(label, words, variant, index):
    result = prose(label, words, variant)
    props = ('<w:keepNext/>' if index % 7 == 0 else '')
    props += '<w:keepLines/>' if variant == 3 and index % 4 == 0 else ''
    if variant == 4 and index % 3 == 0:
        props += '<w:bidi/>'
        result = result.replace(label, escape(label + ' العربية हिन्दी café'))
    return result.replace('<w:pPr>', '<w:pPr>' + props, 1)


def table(family, variant, width):
    headers = 1 + variant % 3 if ('headers' in family or family == 'float-table') else 0
    columns = [width * (2 + variant % 2) // 5]
    columns.append(width - columns[0])
    rows = []
    for row in range(24 + variant * 3):
        head = row < headers
        cant = (family == 'split-forbidden' or family == 'split-oversize' or
                family == 'split-mixed' and row % 2 == 0)
        props = ('<w:tblHeader/>' if head else '') + ('<w:cantSplit/>' if cant else '')
        if family == 'headers-height':
            props += f'<w:trHeight w:val="{340 + variant * 70}" w:hRule="{"exact" if head else "atLeast"}"/>'
        merged = family == 'headers-merged' and head
        cells = []
        for col in range(1 if merged else 2):
            words = 8 + variant * 3 if head else 16 + variant * 9
            if row == headers + 1 and col == 0 and family in ('split-allowed', 'headers-split', 'split-oversize'):
                words = 1700 if family == 'split-oversize' else 350 + variant * 90
            cellprops = f'<w:tcW w:w="{width if merged else columns[col]}" w:type="dxa"/>'
            if merged:
                cellprops += '<w:gridSpan w:val="2"/>'
            if head:
                cellprops += '<w:shd w:fill="D9E5F2"/>'
            cellprops += f'<w:vAlign w:val="{("top", "center", "bottom")[row % 3]}"/>'
            cells.append('<w:tc><w:tcPr>' + cellprops + '</w:tcPr>' +
                         prose(f'{"Header" if head else "Row"} {row + 1} cell {col + 1}.', words, variant + col)
                         + '</w:tc>')
        rows.append('<w:tr><w:trPr>' + props + '</w:trPr>' + ''.join(cells) + '</w:tr>')
    borders = ''.join(f'<w:{side} w:val="single" w:sz="4" w:color="304860"/>'
                      for side in ('top', 'left', 'bottom', 'right', 'insideH', 'insideV'))
    inset = 40 + variant * 30
    return (f'<w:tbl><w:tblPr><w:tblW w:w="{width}" w:type="dxa"/><w:tblLayout w:type="fixed"/>'
            '<w:tblBorders>' + borders + f'</w:tblBorders><w:tblCellMar><w:top w:w="{inset}" w:type="dxa"/>'
            f'<w:bottom w:w="{inset + 20}" w:type="dxa"/><w:left w:w="108" w:type="dxa"/>'
            '<w:right w:w="108" w:type="dxa"/></w:tblCellMar></w:tblPr><w:tblGrid>' +
            ''.join(f'<w:gridCol w:w="{n}"/>' for n in columns) + '</w:tblGrid>' + ''.join(rows) + '</w:tbl>')


def floating(family, variant):
    wrap = {'float-square': 'wrapSquare', 'float-table': 'wrapSquare', 'float-tight': 'wrapTight',
            'float-through': 'wrapThrough', 'float-top-bottom': 'wrapTopAndBottom', 'float-overlay': 'wrapNone'}[family]
    side = ('bothSides', 'left', 'right', 'largest', 'bothSides')[variant]
    if wrap in ('wrapTight', 'wrapThrough'):
        wrapping = (f'<wp:{wrap} wrapText="{side}"><wp:wrapPolygon edited="0"><wp:start x="0" y="0"/>'
                    '<wp:lineTo x="21600" y="0"/><wp:lineTo x="16000" y="21600"/>'
                    f'<wp:lineTo x="0" y="21600"/><wp:lineTo x="0" y="0"/></wp:wrapPolygon></wp:{wrap}>')
    else:
        wrapping = f'<wp:{wrap}' + (f' wrapText="{side}"' if wrap == 'wrapSquare' else '') + '/>'
    cx, cy = (1100000 + variant * 220000, 900000 + variant * 130000)
    return (f'<w:p><w:r><w:drawing><wp:anchor distT="63500" distB="63500" distL="127000" distR="127000" '
            f'simplePos="0" relativeHeight="1" behindDoc="{variant % 2 if family == "float-overlay" else 0}" '
            'locked="0" layoutInCell="1" allowOverlap="1"><wp:simplePos x="0" y="0"/>'
            f'<wp:positionH relativeFrom="column"><wp:posOffset>{variant * 160000}</wp:posOffset></wp:positionH>'
            '<wp:positionV relativeFrom="paragraph"><wp:posOffset>0</wp:posOffset></wp:positionV>'
            f'<wp:extent cx="{cx}" cy="{cy}"/><wp:effectExtent l="0" t="0" r="0" b="0"/>{wrapping}'
            '<wp:docPr id="1" name="Controlled bands" descr="Asymmetric blue red yellow bands"/>'
            '<wp:cNvGraphicFramePr/><a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/picture">'
            '<pic:pic><pic:nvPicPr><pic:cNvPr id="0" name="bands.png"/><pic:cNvPicPr/></pic:nvPicPr>'
            '<pic:blipFill><a:blip r:embed="rImage"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>'
            f'<pic:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="{cx}" cy="{cy}"/></a:xfrm>'
            '<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>'
            '</a:graphicData></a:graphic></wp:anchor></w:drawing></w:r></w:p>')


def preserved_parts(variant):
    # These parts are intentional byte-preservation probes, not fidelity claims.
    return {
        'word/theme/theme1.xml': theme_bytes(),
        'word/settings.xml': xml(f'<w:settings xmlns:w="{W}"><w:zoom w:percent="{90 + variant * 10}"/><w:defaultTabStop w:val="720"/></w:settings>'),
        'word/fontTable.xml': xml(f'<w:fonts xmlns:w="{W}"><w:font w:name="Arial"><w:family w:val="swiss"/></w:font></w:fonts>'),
        'word/webSettings.xml': xml(f'<w:webSettings xmlns:w="{W}"><w:optimizeForBrowser/></w:webSettings>'),
        'customXml/item1.xml': xml(f'<probe xmlns="urn:wordforge:corpus:v1" variant="{variant}"><value>Preserve café &amp; data</value></probe>'),
        'customXml/itemProps1.xml': xml('<ds:datastoreItem xmlns:ds="http://schemas.openxmlformats.org/officeDocument/2006/customXml" '
            'ds:itemID="{78F91A26-26BC-4A86-B9B3-ECF47B9FE654}"><ds:schemaRefs/></ds:datastoreItem>'),
        'customXml/_rels/item1.xml.rels': relationships([('rProps', R + '/customXmlProps', 'itemProps1.xml')]),
        'docProps/core.xml': xml('<cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
            'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Controlled preservation probe</dc:title></cp:coreProperties>'),
        'docProps/custom.xml': xml('<Properties xmlns="http://schemas.openxmlformats.org/officeDocument/2006/custom-properties" '
            'xmlns:vt="http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes">'
            f'<property fmtid="{{D5CDD505-2E9C-101B-9397-08002B2CF9AE}}" pid="2" name="CorpusVariant"><vt:i4>{variant}</vt:i4></property></Properties>'),
    }


def preservation_body(family, variant):
    text = f'Visible preservation probe {variant}.'
    if family == 'preserve-properties':
        return ('<w:p><w:fldSimple w:instr=" DOCPROPERTY CorpusVariant "><w:r>'
                f'<w:t>{variant}</w:t></w:r></w:fldSimple></w:p>')
    if family == 'preserve-custom-xml':
        return ('<w:customXml w:uri="urn:wordforge:corpus:v1" w:element="probe">'
                + paragraph(text) + '</w:customXml>')
    if family == 'preserve-content-control':
        return '<w:sdt><w:sdtPr><w:alias w:val="Corpus control"/><w:tag w:val="probe"/></w:sdtPr><w:sdtContent>' + paragraph(text) + '</w:sdtContent></w:sdt>'
    if family == 'preserve-revisions':
        return ('<w:p><w:pPr><w:pPrChange w:id="3" w:author="Corpus" w:date="2026-01-01T00:00:00Z"><w:pPr><w:jc w:val="right"/></w:pPr></w:pPrChange></w:pPr>'
                '<w:ins w:id="1" w:author="Corpus" w:date="2026-01-01T00:00:00Z"><w:r><w:t>Inserted text.</w:t></w:r></w:ins>'
                '<w:del w:id="2" w:author="Corpus" w:date="2026-01-01T00:00:00Z"><w:r><w:delText>Deleted text.</w:delText></w:r></w:del>'
                '<w:r><w:rPr><w:b/><w:rPrChange w:id="4" w:author="Corpus" w:date="2026-01-01T00:00:00Z"><w:rPr/></w:rPrChange></w:rPr><w:t>Format revision.</w:t></w:r></w:p>')
    if family == 'preserve-math':
        return '<w:p><m:oMath><m:f><m:num><m:r><m:t>x + 1</m:t></m:r></m:num><m:den><m:r><m:t>2</m:t></m:r></m:den></m:f></m:oMath></w:p>'
    if family == 'preserve-bookmarks-fields':
        return ('<w:p><w:bookmarkStart w:id="0" w:name="CorpusTarget"/><w:r><w:t>Target text</w:t></w:r><w:bookmarkEnd w:id="0"/>'
                '<w:hyperlink w:anchor="CorpusTarget"><w:r><w:t>Jump to target</w:t></w:r></w:hyperlink>'
                '<w:fldSimple w:instr=" PAGE "><w:r><w:t>1</w:t></w:r></w:fldSimple></w:p>')
    return paragraph(text)


def make_parts(family, geometry, variant):
    pagew, pageh, top, right, bottom, left, columns = GEOMETRIES[geometry]
    width = (pagew - right - left - (columns - 1) * 480) // columns
    parts = {}
    rels = [('rStyles', R + '/styles', 'styles.xml')]
    body = paragraph(f'Controlled corpus: {family}; geometry {geometry}; variant {variant}.')
    # The five variants change actual XML inputs, not only document names.
    body += ''.join(body_paragraph(f'Lead {i + 1}.', 24 + variant * 8, variant, i) for i in range(2 + variant))
    if family.startswith('split-') or family.startswith('headers-'):
        body += table(family, variant, width)
    elif family.startswith('float-'):
        body += floating(family, variant)
        parts['word/media/bands.png'] = png(variant)
        rels.append(('rImage', R + '/image', 'media/bands.png'))
        if family == 'float-table':
            body += table(family, variant, width)
    else:
        parts.update(preserved_parts(variant))
        for name, kind in [('settings', 'settings'), ('fontTable', 'fontTable'), ('webSettings', 'webSettings')]:
            rels.append(('r' + name, R + '/' + kind, name + '.xml'))
        rels.append(('rCustomXml', R + '/customXml', '../customXml/item1.xml'))
        rels.append(('rTheme', R + '/theme', 'theme/theme1.xml'))
        body += preservation_body(family, variant)
        # Preservation probes interact with row/header layout as well as body text.
        body += table('headers-prefix' if variant % 2 else 'split-mixed', variant, width)
    body += ''.join(body_paragraph(f'Body {i + 1}.', 48 + variant * 12, variant, i) for i in range(22))
    orientation = ' w:orient="landscape"' if pagew > pageh else ''
    section = (f'<w:sectPr><w:pgSz w:w="{pagew}" w:h="{pageh}"{orientation}/>'
               f'<w:pgMar w:top="{top}" w:right="{right}" w:bottom="{bottom}" w:left="{left}" w:header="360" w:footer="360" w:gutter="0"/>'
               f'<w:cols w:num="{columns}" w:space="480"/></w:sectPr>')
    namespaces = (f'xmlns:w="{W}" xmlns:r="{R}" xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math" '
        'xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" '
        'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
        'xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"')
    parts['word/document.xml'] = xml(f'<w:document {namespaces}><w:body>{body}{section}</w:body></w:document>')
    parts['word/styles.xml'] = xml(f'<w:styles xmlns:w="{W}"><w:docDefaults><w:rPrDefault><w:rPr>'
        '<w:rFonts w:ascii="Arial" w:hAnsi="Arial"/><w:sz w:val="24"/></w:rPr></w:rPrDefault></w:docDefaults>'
        '<w:style w:type="paragraph" w:default="1" w:styleId="Normal"><w:name w:val="Normal"/></w:style></w:styles>')
    parts['word/_rels/document.xml.rels'] = relationships(rels)
    rootrels = [('rDocument', R + '/officeDocument', 'word/document.xml')]
    if family.startswith('preserve-'):
        rootrels += [('rCore', 'http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties', 'docProps/core.xml'),
                     ('rCustom', R + '/custom-properties', 'docProps/custom.xml')]
    parts['_rels/.rels'] = relationships(rootrels)
    types = {'word/document.xml': 'application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml',
             'word/styles.xml': 'application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml'}
    for name in ('settings', 'fontTable', 'webSettings'):
        if f'word/{name}.xml' in parts:
            types[f'word/{name}.xml'] = f'application/vnd.openxmlformats-officedocument.wordprocessingml.{name}+xml'
    if family.startswith('preserve-'):
        types.update({'docProps/core.xml': 'application/vnd.openxmlformats-package.core-properties+xml',
                      'word/theme/theme1.xml': 'application/vnd.openxmlformats-officedocument.theme+xml',
                      'docProps/custom.xml': 'application/vnd.openxmlformats-officedocument.custom-properties+xml',
                      'customXml/itemProps1.xml': 'application/vnd.openxmlformats-officedocument.customXmlProperties+xml'})
    parts['[Content_Types].xml'] = xml(f'<Types xmlns="{CT}"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/>' +
        ''.join(f'<Override PartName="/{name}" ContentType="{kind}"/>' for name, kind in sorted(types.items())) + '</Types>')
    return parts


def write_package(path, parts):
    with ZipFile(path, 'w', compression=ZIP_DEFLATED, compresslevel=9) as package:
        for name, data in sorted(parts.items()):
            info = ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = ZIP_DEFLATED
            info.create_system = 0
            info.external_attr = 0o600 << 16
            package.writestr(info, data, compresslevel=9)


def validate_package(path):
    with ZipFile(path) as package:
        if package.testzip() is not None:
            raise ValueError(f'ZIP CRC failure: {path.name}')
        names = package.namelist()
        if len(names) != len(set(names)):
            raise ValueError('Duplicate package entries')
        hashes = {}
        for name in names:
            data = package.read(name)
            hashes[name] = sha(data)
            if name.endswith(('.xml', '.rels')):
                root = ET.fromstring(data)
                if name.endswith('.rels'):
                    source = '' if name == '_rels/.rels' else name.split('/_rels/')[0]
                    for rel in root:
                        target = posixpath.normpath(posixpath.join(source, rel.attrib['Target']))
                        if target not in names:
                            raise ValueError(f'Unresolved relationship: {name} -> {target}')
        doc = ET.fromstring(package.read('word/document.xml'))
        if doc.find(f'{{{W}}}body/{{{W}}}sectPr') is None:
            raise ValueError('Missing section geometry')
        types = ET.fromstring(package.read('[Content_Types].xml'))
        defaults = {e.attrib['Extension'] for e in types if e.tag == f'{{{CT}}}Default'}
        overrides = {e.attrib['PartName'].lstrip('/') for e in types if e.tag == f'{{{CT}}}Override'}
        for name in names:
            if name != '[Content_Types].xml' and name not in overrides and name.rsplit('.', 1)[-1] not in defaults:
                raise ValueError(f'Missing content type: {name}')
        for tr in doc.iter(f'{{{W}}}tbl'):
            seen_body = False
            for row in tr.findall(f'{{{W}}}tr'):
                header = row.find(f'{{{W}}}trPr/{{{W}}}tblHeader') is not None
                if seen_body and header:
                    raise ValueError('Noncontiguous header prefix')
                seen_body |= not header
        return hashes


def check(out):
    manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
    if manifest['schema_version'] != VERSION or manifest['word_verified'] is not False:
        raise ValueError('Unexpected manifest version or verification status')
    combinations = {(e['family'], e['parameters']['geometry'], e['parameters']['variant'])
                    for e in manifest['documents']}
    wanted = {(family, geometry, variant) for family in FAMILIES
              for geometry in range(4) for variant in range(5)}
    if combinations != wanted or len(manifest['documents']) != len(wanted):
        raise ValueError('Missing or duplicate scenario combinations')
    expected = {entry['file'] for entry in manifest['documents']}
    actual = {p.name for p in out.glob('*.docx')}
    if actual != expected:
        raise ValueError('DOCX inventory differs from manifest')
    for entry in manifest['documents']:
        path = out / entry['file']
        if sha(path.read_bytes()) != entry['sha256'] or validate_package(path) != entry['parts_sha256']:
            raise ValueError(f'Checksum mismatch: {path.name}')
        # Recreate each package in memory to verify source/manifest agreement too.
        params = entry['parameters']
        rebuilt = make_parts(entry['family'], params['geometry'], params['variant'])
        if {name: sha(data) for name, data in rebuilt.items()} != entry['parts_sha256']:
            raise ValueError(f'Generator drift: {path.name}')
        archive = BytesIO()
        write_package(archive, rebuilt)
        if sha(archive.getvalue()) != entry['sha256']:
            raise ValueError(f'Archive is not reproducible: {path.name}')
    return {'documents': len(expected), 'families': dict(sorted(Counter(e['family'] for e in manifest['documents']).items())),
            'geometry_distribution': dict(sorted(Counter(str(e['parameters']['geometry']) for e in manifest['documents']).items())),
            'checks': ['ZIP CRC', 'XML parse', 'internal relationship targets', 'section geometry',
                       'content type coverage', 'contiguous header prefixes',
                       'package SHA-256', 'part SHA-256', 'regenerated part equality',
                       'byte-identical regenerated ZIP', 'complete scenario cross product', 'exact inventory'],
            'word_verified': False}


def generate(out):
    out.mkdir(parents=True, exist_ok=True)
    old_manifest = out / 'manifest.json'
    previous = {}
    if old_manifest.exists():
        old = json.loads(old_manifest.read_text(encoding='utf-8'))
        if old.get('generator') != 'tools/fidelity/expand_word_corpus.py':
            raise ValueError('Output directory belongs to another generator')
        previous = {entry['file']: entry['sha256'] for entry in old['documents']}
    entries = []
    for family in FAMILIES:
        for geometry in range(4):
            for variant in range(5):
                filename = f'expanded-{family}-g{geometry}-v{variant}.docx'
                path = out / filename
                parts = make_parts(family, geometry, variant)
                # Permit upgrades of our untouched generated files, never local edits.
                if path.exists() and sha(path.read_bytes()) != previous.get(filename):
                    if validate_package(path) != {n: sha(d) for n, d in parts.items()}:
                        raise ValueError(f'Refusing to overwrite different input: {path}')
                write_package(path, parts)
                entries.append({'file': filename, 'family': family, 'parameters': {'geometry': geometry, 'variant': variant},
                    'sha256': sha(path.read_bytes()), 'parts_sha256': validate_package(path),
                    'word_reference_status': 'pending'})
    manifest = {'schema_version': VERSION, 'generator': 'tools/fidelity/expand_word_corpus.py',
                'generator_sha256': sha(Path(__file__).read_bytes()), 'word_verified': False,
                'theme_source': {'file': 'tests/fixtures/python-docx-basic.docx',
                                 'part': 'word/theme/theme1.xml', 'sha256': sha(theme_bytes())},
                'families': FAMILIES, 'geometries_twips': GEOMETRIES,
                'geometry_fields': ['width', 'height', 'top', 'right', 'bottom', 'left', 'columns'],
                'variant_meaning': '0..4: increasing lead/body text, row insets, row heights, header count, image size/offset/wrap side; v3 keep-lines; v4 multilingual/bidi.',
                'documents': entries}
    schema = {'$schema': 'https://json-schema.org/draft/2020-12/schema', 'title': 'Controlled Word corpus manifest v1',
        'type': 'object', 'required': ['schema_version', 'generator_sha256', 'word_verified', 'families', 'documents'],
        'properties': {'schema_version': {'const': VERSION}, 'word_verified': {'const': False},
            'generator_sha256': {'type': 'string', 'pattern': '^[0-9a-f]{64}$'},
            'documents': {'type': 'array', 'minItems': 400, 'items': {'type': 'object',
                'required': ['file', 'family', 'parameters', 'sha256', 'parts_sha256', 'word_reference_status'],
                'properties': {'file': {'type': 'string', 'pattern': '^expanded-.*[.]docx$'},
                    'family': {'enum': list(FAMILIES)}, 'sha256': {'type': 'string', 'pattern': '^[0-9a-f]{64}$'},
                    'parameters': {'type': 'object', 'required': ['geometry', 'variant'], 'properties': {
                        'geometry': {'type': 'integer', 'minimum': 0, 'maximum': 3},
                        'variant': {'type': 'integer', 'minimum': 0, 'maximum': 4}}},
                    'parts_sha256': {'type': 'object', 'additionalProperties': {'type': 'string', 'pattern': '^[0-9a-f]{64}$'}},
                    'word_reference_status': {'const': 'pending'}}}}}}
    for name, data in [('manifest.json', manifest), ('manifest.schema.json', schema)]:
        (out / name).write_text(json.dumps(data, indent=2, ensure_ascii=False) + '\n', encoding='utf-8', newline='\n')
    return check(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--check', action='store_true', help='Validate existing inputs without writing them')
    args = parser.parse_args()
    report = check(args.out) if args.check else generate(args.out)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
