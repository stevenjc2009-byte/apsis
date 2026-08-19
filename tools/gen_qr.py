#!/usr/bin/env python3
"""Generate the release QR code for APSIS.

Step 11.3. A 3DS QR is scanned off a phone or a monitor by someone standing in
front of it, so this errs heavily towards being readable rather than small:
error-correction level H (30% recoverable), a fat quiet zone, and 12 screen
pixels per module.

THE URL IS NOT HARDCODED, and that is deliberate. APSIS has no repository and no
release yet, so there is no download URL to encode; inventing a plausible-looking
one would produce a QR that scans perfectly and leads nowhere, which is worse than
having no QR at all. Pass the real URL when there is one:

    python tools/gen_qr.py https://github.com/<user>/<repo>/releases/download/v1.0.0/apsis.cia

Writes gfx/qr.png by default. The output is deterministic: the same URL always
produces the same file, so a regenerated QR can be diffed against the shipped one.
"""

import sys
from pathlib import Path

try:
    import qrcode
    from qrcode.constants import ERROR_CORRECT_H
except ImportError:
    sys.exit("gen_qr.py: the 'qrcode' package is not installed. pip install qrcode[pil]")

# Self-locating, like every other tool in here: resolve against this file, not the
# caller's cwd, so it works from anywhere.
ROOT = Path(__file__).resolve().parent.parent

BOX_PIXELS = 12   # screen pixels per QR module
BORDER     = 6    # quiet zone, in modules; the spec's minimum is 4


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__.strip())

    url = argv[1]
    out = Path(argv[2]) if len(argv) > 2 else ROOT / "gfx" / "qr.png"

    if not url.startswith(("http://", "https://")):
        sys.exit("gen_qr.py: refusing to encode %r - a release QR must be an http(s) URL." % url)

    qr = qrcode.QRCode(
        version=None,                    # smallest version that fits the URL
        error_correction=ERROR_CORRECT_H,
        box_size=BOX_PIXELS,
        border=BORDER,
    )
    qr.add_data(url)
    qr.make(fit=True)

    img = qr.make_image(fill_color="black", back_color="white").convert("RGB")
    out.parent.mkdir(parents=True, exist_ok=True)
    img.save(out)

    print("gen_qr.py: %s" % out)
    print("           url      %s" % url)
    print("           version  %d (%d x %d modules)" % (qr.version, qr.modules_count, qr.modules_count))
    print("           image    %d x %d px" % img.size)


if __name__ == "__main__":
    main(sys.argv)
