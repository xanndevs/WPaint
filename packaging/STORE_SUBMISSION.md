# Store publishing

WPaint is released under `GPL-3.0-or-later`. AppStream metadata lives in
`packaging/io.github.xanndevs.WPaint.metainfo.xml`, the desktop entry and icon
use the app ID `io.github.xanndevs.WPaint`, plain app screenshots are in
`packaging/screenshots/`, and the 1920×1080 store gallery images are in
`packaging/store-images/`.

## Ubuntu App Center / Snap Store

Ubuntu App Center installs snaps from the Snap Store. The snap recipe is
`snap/snapcraft.yaml`; it targets `core24` with the `kde-neon-6` extension,
which supplies Qt 6 through the KDE content snaps.

Build and test locally:

```sh
sudo snap install snapcraft --classic
sudo snap install lxd
sudo lxd init --auto

snapcraft
sudo snap install --dangerous ./wpaint_*.snap
wpaint
sudo snap remove wpaint
```

Publish the first revision (Ubuntu One account at https://snapcraft.io):

```sh
snapcraft login
snapcraft register wpaint
snapcraft upload --release=edge ./wpaint_*.snap
sudo snap install --edge wpaint
wpaint
# Once edge looks good:
snapcraft release wpaint <revision> stable
```

The snap name `wpaint` was available when this packaging was added. Snap Store
listing metadata (title, summary, description, license) comes from
`snap/snapcraft.yaml`; the store icon is `snap/gui/wpaint.png`; the AppStream
metadata is parsed by the build. Upload the screenshots from
`packaging/store-images/` (or `packaging/screenshots/`) in the Snapcraft
dashboard if the listing does not pick them up automatically.

For automatic releases on future `v*` tags, create a store credential and add
it as the repository secret `SNAPCRAFT_STORE_CREDENTIALS`:

```sh
snapcraft export-login --snaps wpaint \
  --acls package_access,package_push,package_update,package_release \
  snapcraft-store-credentials.txt
```

Paste the contents of `snapcraft-store-credentials.txt` into the secret. The
`.github/workflows/snap.yml` workflow builds every tag and publishes to `stable`
only when that secret is present.

## Arch / Shelly (AUR)

Shelly is an Arch package manager, not a central store: it surfaces packages
from the AUR, Flathub (when the Flatpak backend is installed), and AppImages.
Publishing the package to the AUR makes it searchable and installable in Shelly.

Create an account at https://aur.archlinux.org and add an SSH key, then:

```sh
git clone ssh://aur@aur.archlinux.org/wpaint.git
cd wpaint
cp /path/to/WPaint/packaging/aur/PKGBUILD .
cp /path/to/WPaint/packaging/aur/LICENSE .
cp /path/to/WPaint/packaging/aur/.SRCINFO .
makepkg --printsrcinfo > .SRCINFO
makepkg -si
git add PKGBUILD .SRCINFO LICENSE
git commit -m "Initial import: wpaint 1.2.0"
git push
```

The package name `wpaint` was available when this packaging was added. Update
`pkgver`, the source checksum, `.SRCINFO` (with `makepkg --printsrcinfo`), and the
`LICENSE` hash on each release. The `package()` function handles both the legacy
`packaging/wpaint.desktop` filenames and the app-ID desktop/icon/metainfo
filenames used from v1.2.0 onward.

Users on Arch-based systems can then install with `sudo pacman -S --needed base-devel git`
followed by `yay -S wpaint` or by searching for `wpaint` in Shelly.

## Flathub (GNOME Software, KDE Discover, Shelly Flatpak backend)

Flathub requires a submission pull request to
https://github.com/flathub/flathub (against the `new-pr` branch) with the app
manifest at the top level. Flathub's current policy explicitly prohibits
AI-generated or AI-assisted manifests and AI-opened submission pull requests,
so that manifest and the submission must be written and opened by a human
maintainer, and any AI-assisted material in the project should be disclosed to
the reviewers in the submission.

Prerequisites already prepared in this repository:

- `LICENSE` (GPL-3.0-or-later)
- `packaging/io.github.xanndevs.WPaint.metainfo.xml` (passes
  `appstreamcli validate`)
- App-ID-matching desktop entry and icon installed by CMake
- Screenshots under `packaging/screenshots/` and store images under
  `packaging/store-images/`

Before submitting, make sure the screenshot URLs in the metainfo point at the
release tag or commit being submitted rather than `main` (Flathub guidelines
require a tag/commit URL), then write the manifest against the current KDE Qt 6
runtime (for example `org.kde.Platform` / `org.kde.Sdk`, `runtime-version` of
the latest supported Qt 6 branch). Build the app with CMake and pass
`-DWPAINT_DEPLOY_QT=OFF` so the Flatpak uses the runtime's Qt rather than
bundling another copy. Test the build and linter locally as described at
https://docs.flathub.org/docs/for-app-authors/submission, then open the
submission PR from the maintainer's own GitHub account.
