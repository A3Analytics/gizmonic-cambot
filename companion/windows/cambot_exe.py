"""Entry point for the Windows `cambot.exe` (PyInstaller).

Double-clicking the .exe opens a console window that shows the address and
opens the browser. Closing that window, or Ctrl+C in it, stops the companion.
If it stops at once (for example, the port is in use by something else), the
window waits for Enter so that the message can be read.
"""

import sys

from cambot.cli import main

if __name__ == "__main__":
    try:
        code = main()
    except SystemExit as exc:
        code = exc.code if isinstance(exc.code, int) else 1
    if code and sys.stdin and sys.stdin.isatty():
        input("Press Enter to close this window.")
    sys.exit(code)
