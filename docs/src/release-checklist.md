# Release checklist

What to do for a firmware release and for a `cambot` package on PyPI. Both are
published. Steps marked **Owner** need the owner's GitHub or PyPI account.

## 1. License

The software is Apache-2.0. `USE_POLICY.md` is a request, not a license term.

- [x] The license is decided and on `main` (`LICENSE.md`, `licenses/`).
- [x] The `cambot` package says `Apache-2.0` and carries the license text
      (`companion/LICENSE.txt`).
- [x] The firmware release carries `LICENSE.txt` and `THIRD_PARTY_NOTICES.txt`.
      `firmware/tools/third_party_notices.py` writes the notices from the build,
      and CI fails when the firmware links a library whose license is not known.

## 2. Firmware release

Done for v0.1.0, published on 16 December 2026. v0.1.1 followed on 17 December;
its release files were checked but not flashed, because the one change was tried
on a camera from a build of `main`. Repeat this for the next version.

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

Done for 0.1.0 with firmware v0.1.1, uploaded on 17 December 2026. The first
three steps were needed once. For the next version, start at the version check.

- [x] **Owner:** make a PyPI account at <https://pypi.org/account/register/> and
      turn on two-factor sign-in.
- [x] **Owner:** at <https://pypi.org/manage/account/publishing/>, add a
      **pending publisher** for GitHub:

  | Field | Value |
  |---|---|
  | PyPI project name | `cambot` |
  | Owner | `A3Analytics` |
  | Repository name | `gizmonic-cambot` |
  | Workflow name | `publish-companion.yml` |
  | Environment name | `pypi` |

- [x] **Owner:** in the GitHub repository, **Settings > Environments**, create
      `pypi`. Add yourself as a required reviewer, and allow only the `main`
      branch.
- [x] Check the version in `companion/src/cambot/__init__.py`. PyPI never accepts
      the same version twice, even after a delete.
- [x] The browser setup page is on `main` and the firmware release above is
      published. The workflow puts that release's firmware in the package.
- [x] **Owner:** start the upload from **Actions > Publish companion to PyPI >
      Run workflow**, on `main`, with that version and the firmware tag. Approve it when GitHub asks.
- [x] In empty folders, run `pipx install cambot`, then `cambot`. Then try
      `uvx cambot`. (For 0.1.0 this was one Mac; no clean laptop yet.)
- [x] Change the install steps to `pipx install cambot` in
      `companion/README.md`, `fixr/SETUP.md` (S1 and Appendix B) and `README.md`.

## 4. `cambot.exe` for Windows

Publishing a release runs **Windows cambot.exe**, which attaches `cambot.exe`
and `cambot.exe.sha256` to it. The install steps point to it.

- [ ] **Owner, once:** v0.1.1 was published before this workflow. Start
      **Actions > Windows cambot.exe > Run workflow** on `main` with `release`
      set to `v0.1.1`.
- [ ] After each release, check that the release page lists `cambot.exe`.
- [ ] On a Windows PC, download it from the release page with Edge, double-click
      it, then run `companion/windows/test-windows.ps1` next to it. Note what
      SmartScreen and the Firewall showed.
- [ ] Optional: sign it (Azure Artifact Signing, about $10 a month) so the
      **Windows protected your PC** screen goes away as reputation builds.
