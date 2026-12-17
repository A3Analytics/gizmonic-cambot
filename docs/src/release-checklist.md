# Release checklist

What to do for a firmware release and for the first `cambot` package on PyPI. The
firmware is published; the package is not. Steps marked **Owner** need
the owner's GitHub or PyPI account.

## 1. License

The software is Apache-2.0. `USE_POLICY.md` is a request, not a license term.

- [x] The license is decided and on `main` (`LICENSE.md`, `licenses/`).
- [x] The `cambot` package says `Apache-2.0` and carries the license text
      (`companion/LICENSE.txt`).
- [x] The firmware release carries `LICENSE.txt` and `THIRD_PARTY_NOTICES.txt`.
      `firmware/tools/third_party_notices.py` writes the notices from the build,
      and CI fails when the firmware links a library whose license is not known.

## 2. Firmware release

Done for v0.1.0, published on 16 December 2026. Repeat it for the next version.

- [x] CI is green on `main`.
- [x] Tag `main` and push the tag. This makes a **draft**, never a published
      release:

  ```bash
  git tag -a v0.1.0 -m "Cambot firmware v0.1.0" origin/main
  ```

  ```bash
  git push origin v0.1.0
  ```

- [x] When the Release workflow is green, download the draft's files into an
      empty folder and check them:

  ```bash
  gh release download v0.1.0 --repo A3Analytics/gizmonic-cambot --dir cambot-v0.1.0
  ```

  ```bash
  (cd cambot-v0.1.0 && shasum -a 256 -c SHA256SUMS)
  ```

- [x] Flash a spare camera with the merged image (`fixr/SETUP.md` S4, option A)
      and set it up from the start. **This erases its settings.** (For v0.1.0 this
      was checked up to waiting for Wi-Fi.)
- [x] Update a camera that is already set up with `write_flash @flash_args`, and
      check that it keeps its Wi-Fi and password.
- [x] **Owner:** open the draft on GitHub, read the notes, and press **Publish
      release**. Leave *Set as a pre-release* off, or the `releases/latest`
      links in the setup guide do not work.
- [x] Remove "not available yet" from `fixr/SETUP.md` (the status note, S4 and
      Appendix B) and from `README.md`.
- [ ] Delete the trial draft and its tag, if they are still there:

  ```bash
  gh release delete v0.1.0-rc1 --repo A3Analytics/gizmonic-cambot --cleanup-tag
  ```

## 3. `cambot` on PyPI

`cambot` was free on 16 December 2026. A pending publisher does not reserve the
name; only the first upload does.

- [ ] **Owner:** make a PyPI account at <https://pypi.org/account/register/> and
      turn on two-factor sign-in.
- [ ] **Owner:** at <https://pypi.org/manage/account/publishing/>, add a
      **pending publisher** for GitHub:

  | Field | Value |
  |---|---|
  | PyPI project name | `cambot` |
  | Owner | `A3Analytics` |
  | Repository name | `gizmonic-cambot` |
  | Workflow name | `publish-companion.yml` |
  | Environment name | `pypi` |

- [ ] **Owner:** in the GitHub repository, **Settings > Environments**, create
      `pypi`. Add yourself as a required reviewer, and allow only the `main`
      branch.
- [ ] Check the version in `companion/src/cambot/__init__.py`. PyPI never accepts
      the same version twice, even after a delete.
- [ ] The browser setup page is on `main` and the firmware release above is
      published. The workflow puts that release's firmware in the package.
- [ ] **Owner:** start the upload from **Actions > Publish companion to PyPI >
      Run workflow**, on `main`, with that version and the firmware tag. Approve it when GitHub asks.
- [ ] On a computer without this repository, run `pipx install cambot`, then
      `cambot`. Then try `uvx cambot`.
- [ ] Change the install steps to `pipx install cambot` in
      `companion/README.md`, `fixr/SETUP.md` (S1 and Appendix B) and `README.md`.
