# Third-party code in the setup page

| File | From | License |
|---|---|---|
| `esptool-js-0.7.1.js` | `bundle.js` of [esptool-js](https://github.com/espressif/esptool-js) 0.7.1 from npm, unchanged. SHA-256 `d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456` | Apache-2.0 (`esptool-js-LICENSE.txt`) |

That bundle contains [pako](https://github.com/nodeca/pako) 2.x (MIT and Zlib)
and [atob-lite](https://www.npmjs.com/package/atob-lite) 2.x (MIT); their
notices are in `bundled-licenses.txt`. It also carries Espressif's flasher
stubs, which esptool-js ships under its own license.

To update: `npm pack esptool-js@VERSION`, copy `bundle.js` and `LICENSE` here,
and change the file name in `../page.js`, this table and
`test/companion/setup_page.test.js`.

## Why not ESP Web Tools

ESP Web Tools 10.5.2 was the other choice; it uses esptool-js underneath. It
also flashes at 115200 baud, but the baud is fixed in its code. It reports
failures as a few general codes, so it cannot show the fixes in section 3.2 of
the MVP requirements. It asks only whether to erase, without looking at the
board, and it brings its own dialogs and a UI framework.
