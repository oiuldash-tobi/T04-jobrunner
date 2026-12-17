#!/bin/sh
# makes report.pdf in the repo root from docs/report/report.md
# needs pandoc and chrome (only for the report, not for make)
set -e
cd "$(dirname "$0")"

command -v pandoc >/dev/null || {
    echo "build.sh: pandoc not found (Ubuntu: sudo apt install pandoc, Mac: brew install pandoc)" >&2; exit 1; }

CHROME=$(command -v google-chrome || command -v chromium || command -v chromium-browser)
MAC_CHROME="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
[ -z "$CHROME" ] && [ -x "$MAC_CHROME" ] && CHROME=$MAC_CHROME
[ -n "$CHROME" ] || {
    echo "build.sh: Chrome or Chromium not found (Ubuntu: sudo apt install chromium-browser)" >&2; exit 1; }

pandoc report.md --standalone --embed-resources --css style.css \
       --metadata lang=en -o report.html
"$CHROME" --headless --no-sandbox --disable-gpu --no-pdf-header-footer \
          --print-to-pdf=../../report.pdf report.html 2>/dev/null
rm -f report.html

if command -v pdfinfo >/dev/null; then
    PAGES=$(pdfinfo ../../report.pdf | awk '/^Pages:/ {print $2}')
else
    PAGES=$(grep -ac '/Type */Page[^s]' ../../report.pdf || true)
fi
echo "report.pdf: $PAGES page(s) (limit: 4)"
[ "$PAGES" -le 4 ] || echo "WARNING: report.pdf is longer than 4 pages" >&2
