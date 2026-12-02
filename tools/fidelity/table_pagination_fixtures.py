"""Create small DOCX inputs for Word-reference table pagination measurements.

These are inputs only. Generate authoritative PDFs with word-reference.ps1.
"""
import argparse
from pathlib import Path
from xml.sax.saxutils import escape
from zipfile import ZIP_DEFLATED, ZipFile


def paragraph(text, pitch=240):
    return (f'<w:p><w:pPr><w:spacing w:before="0" w:after="0" w:line="{pitch}" '
            'w:lineRule="auto"/><w:widowControl w:val="0"/></w:pPr>'
            '<w:r><w:rPr><w:rFonts w:ascii="Arial" w:hAnsi="Arial"/>'
            '<w:sz w:val="24"/></w:rPr><w:t xml:space="preserve">'
            + escape(text) + '</w:t></w:r></w:p>')


def row(left, right, header=False, cant_split=False, right_pitch=240):
    props = ('<w:tblHeader/>' if header else '') + ('<w:cantSplit/>' if cant_split else '')
    cells = ''.join('<w:tc><w:tcPr><w:tcW w:w="2520" w:type="dxa"/></w:tcPr>'
                    + paragraph(text, pitch) + '</w:tc>'
                    for text, pitch in ((left, 240), (right, right_pitch)))
    return '<w:tr><w:trPr>' + props + '</w:trPr>' + cells + '</w:tr>'


def write(path, rows):
    ns = 'http://schemas.openxmlformats.org/wordprocessingml/2006/main'
    border = ''.join(f'<w:{side} w:val="single" w:sz="4" w:color="000000"/>'
                     for side in ('top', 'left', 'bottom', 'right', 'insideH', 'insideV'))
    table = ('<w:tbl><w:tblPr><w:tblW w:w="5040" w:type="dxa"/>'
             '<w:tblLayout w:type="fixed"/><w:tblBorders>' + border + '</w:tblBorders>'
             '<w:tblCellMar><w:top w:w="40" w:type="dxa"/>'
             '<w:bottom w:w="60" w:type="dxa"/><w:left w:w="108" w:type="dxa"/>'
             '<w:right w:w="108" w:type="dxa"/></w:tblCellMar></w:tblPr>'
             '<w:tblGrid><w:gridCol w:w="2520"/><w:gridCol w:w="2520"/></w:tblGrid>'
             + ''.join(rows) + '</w:tbl>')
    document = (f'<w:document xmlns:w="{ns}"><w:body>' + table + paragraph('Following body.')
                + '<w:sectPr><w:pgSz w:w="6000" w:h="4800"/>'
                '<w:pgMar w:top="480" w:right="480" w:bottom="480" w:left="480"/>'
                '</w:sectPr></w:body></w:document>')
    with ZipFile(path, 'w', ZIP_DEFLATED) as package:
        package.writestr('[Content_Types].xml',
            '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>'
            '</Types>')
        package.writestr('_rels/.rels',
            '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>'
            '</Relationships>')
        package.writestr('word/document.xml', document)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--mixed-pitch', action='store_true')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    text = ' '.join(f'word{i:03d}' for i in range(90))
    if args.mixed_pitch:
        write(args.out / 'mixed-pitch.docx',
              [row(text, ' '.join(f'item{i:03d}' for i in range(90)), right_pitch=324)])
        return
    write(args.out / 'tall-row.docx', [row(text, 'Short cell.')])
    write(args.out / 'staggered-cells.docx', [row(text, ' '.join(f'item{i}' for i in range(70)))])
    headers = [row('First header', 'Column two', header=True),
               row('Second header', 'Subheading', header=True)]
    write(args.out / 'repeated-headers.docx', headers +
          [row(f'Row {i}. Alpha bravo charlie delta echo.', f'Value {i}.') for i in range(18)])
    write(args.out / 'header-and-split.docx', headers + [row(text, 'Short cell.')])
    write(args.out / 'cant-split.docx',
          [row(f'Row {i}. Alpha bravo charlie delta echo foxtrot golf hotel.',
               f'Value {i}.', cant_split=True) for i in range(8)])


if __name__ == '__main__':
    main()
