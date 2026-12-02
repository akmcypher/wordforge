# Split table rows with mixed line spacing

Microsoft Word 16.0.20625 exported a two-cell row with 90 distinct words in
each cell, using 1.0 and 1.35 line spacing. The source, Word PDF and Word
facts passed checksum verification. Regenerate the input with
`python tools/fidelity/table_pagination_fixtures.py --out <directory> --mixed-pitch`.

The 0.6.21 renderer reported that a table line was taller than the writing
area. Each line fit on its own. The shared cut was pulled back repeatedly by
the two cells' different line positions until it could fit neither cell.
The new layout advances each cell across its own whole-line cuts and gives
all cells the tallest fragment's rectangle height.

The candidate rendered five pages, matching Word, and matched all 182
reference words and their line starts. Of those words, 89.01% were on the
same page. On the first four pages the right cell held 20 words per page in
Wordforge and 18 in Word. The comparison at 150, 200 and 300 DPI still flags
vertical and horizontal positioning and pagination. The lowest 150-DPI
SSIM was 0.549. The five earlier Word table fixtures retained page assignment
for all 675 matched words.
