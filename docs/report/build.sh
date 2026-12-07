#!/bin/sh
# Builds report.pdf in the repository root from docs/report/report.md.
# Needs pandoc and Google Chrome or Chromium (not needed to build the programs).
set -e
cd "$(dirname "$0")"

CHROME=$(command -v google-chrome || command -v chromium || command -v chromium-browser)
[ -n "$CHROME" ] || { echo "build.sh: Chrome or Chromium not found" >&2; exit 1; }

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
