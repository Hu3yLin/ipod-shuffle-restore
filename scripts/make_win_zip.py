#!/usr/bin/env python3
"""Build the downloadable Windows archive.

Usage: make_win_zip.py <stage-dir> <out.zip> <exe> [<exe> ...]

The archive contains README.md plus the given executables, all at the top
level, so users can unzip anywhere and double-click the GUI.
"""
import os
import sys
import zipfile


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    stage, out = argv[1], argv[2]
    names = ["README.md"] + argv[3:]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in names:
            path = os.path.join(stage, name)
            if not os.path.exists(path):
                print("missing: %s" % path, file=sys.stderr)
                return 1
            z.write(path, name)
    print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
