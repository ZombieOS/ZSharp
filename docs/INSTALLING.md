# Installing the Z# Virtual Machine

Z# provides small bootstrap installers for Windows, Linux, and macOS.
The installer itself does not contain the ZVM. It asks the official update
endpoint for the newest runtime for the current operating system and CPU,
downloads `assets/download/ZVM-LATEST.zip` over HTTPS, verifies the archive,
extracts only the matching runtime, and verifies that runtime's exact byte size
and SHA-256 before installing it.

## Update channels

The Z# Hub stores three per-user update preferences:

- **Auto updates** installs stable releases without requiring a manual check.
- **Beta updates** makes the Hub's manual update check use `beta.js`.
- **Auto beta updates** enables both options and installs beta releases
  automatically. Turning beta updates off also turns automatic beta updates off.

Stable releases are published through `update.js`; beta releases are published
through `beta.js`, so stable installations do not receive beta builds.

Gen 2 betas use release names such as `2.0.0.0-beta4`. A higher beta number
sorts later, and the full `2.0.0.0` release sorts after every beta of that
version. Projects still target `ZSharp: [2.0.0.0]:`.

Fresh CMake configurations build stable Gen 2 by default. Use a new build
directory when switching from a beta. To reuse an old build directory, set
`-DZSHARP_GEN2_PREVIEW=ON -DZSHARP_BETA_RELEASE_VERSION= -DZSHARP_UPDATE_VERSION=`
and turn off both `ZSHARP_TRIAL_RYPE_REMAINDER` and `ZSHARP_TRIAL_RYPE_UTC`.
Check `zsharp --version` and `zsharp runtime-info` for `Z# 2.0.0.0` and `ZVM: C23`.
To build the legacy runtime, use `-DZSHARP_GEN2_PREVIEW=OFF` in a fresh directory.

Build Beta 4 with `-DZSHARP_GEN2_PREVIEW=ON`,
`-DZSHARP_BETA_RELEASE_VERSION=2.0.0.0-beta4`, and
`-DZSHARP_UPDATE_VERSION=1.99.0.4`. The live beta feed sets
`releaseVersion` to the public name and `latestVersion` to `1.99.0.4`.
Earlier installers use the numeric field to upgrade from earlier releases.
New installers also accept the suffixed release name directly in
`latestVersion` and as a `--current-version` argument. When the full
release ships, publish its manifest to both channels so users who opted
into beta updates receive it.

To generate dual version metadata with `commands/build-installers.ps1`, add
`-Beta -Version 1.99.0.4 -ReleaseVersion 2.0.0.0-beta4`.

### Choosing the desktop runtime

Stable desktop builds contain only the C23 VM. Starting with the local
Gen 2 Beta 4.5 preview, desktop beta builds also include a small RYPE module.
There is no separate RYPE download or change to Z# programs.

Once a compatible beta is published, enable **Beta updates** in Hub and
choose **Update Z#** to install it. Automatic beta installation is optional.
The beta checks the saved preference when a process starts. Turn off
**Beta updates** and relaunch your program to use C23 immediately. Running
programs keep their original mode. This changes the code path without
downgrading the installed version. The next eligible stable update installs
the C23-only build.

Run `zsharp runtime-info` to see the active mode. The beta uses RYPE for
integer `%` when the dividend has at least 48 digits and the divisor's
absolute value is between 1 and 2,147,483,647. C23 handles everything else,
including errors and time conversion. See the [implementation and tests](../native/rype/README.md).

### Local Beta 4.5 builds

To build the desktop panel preview in a separate directory, run

```sh
cmake -S . -B build-beta45 -DZSHARP_GEN2_PREVIEW=ON -DZSHARP_BETA_RELEASE_VERSION=2.0.0.0-beta4.5 -DZSHARP_UPDATE_VERSION=
cmake --build build-beta45 --target zsharp
```

Run the resulting executable with `run examples/desktop-panels/Settings.zsharp`.
Set `ZSHARP_SKIP_UPDATE_CHECK=1`, `ZSHARP_SKIP_DESKTOP_INTEGRATION=1` and
`ZSHARP_SKIP_ASSOCIATION_INSTALL=1` for local testing alongside an installation.
The preview compares beta revisions numerically. Beta 4.5 follows Beta 4 and
precedes Beta 4.10, Beta 5 and the final release. The published Beta 4
installers reject dotted beta labels. Keep Beta 4.5 local. To reach those
installations via Hub, use a whole-number beta with the matching migration
counter. For example, a Beta 5 build would use
`-DZSHARP_BETA_RELEASE_VERSION=2.0.0.0-beta5 -DZSHARP_UPDATE_VERSION=1.99.0.5`,
stage the runtimes with `-RuntimeVersion 1.99.0.5`, then build the beta
archive with `-Beta -Version 1.99.0.5 -ReleaseVersion 2.0.0.0-beta5`.
This keeps the displayed version, updater counter and beta manifest aligned.

## 1.4.0.1 server migration

Version 1.4.0.1 moves official update requests from
`https://www.zsharp.zombieos.com` to `https://zsharp.zombieos.com`.

1. Build fresh 1.4.0.1 runtimes and installers. Stage the new website's
   `update.js`, `beta.js`, downloads and checksums before distributing the patch.
2. Restore DNS and HTTPS for the previous `www` hostname, and serve a stable
   `update.js` advertising 1.4.0.1 there. Its download URL must point to a
   reachable, verified 1.4.0.1 archive. The old server can host that archive too.
   Also serve that migration release through the previous `beta.js` endpoint
   for installations with beta updates enabled.
3. Existing installations check the previous hostname and install 1.4.0.1.
   The patched runtime then explicitly passes the new stable or beta manifest
   to its installed updater, including an older bootstrap that retains the
   previous default URL.
4. Publish subsequent releases on the new hostname. Keep the previous HTTPS
   update route available for users who have not received the migration patch.

The installer builder's `-BaseUrl` controls generated archive URLs;
`-InstallerBaseUrl` independently controls the future update and test-app URLs
compiled into fresh installers. Both default to the new hostname. To host the
migration archive on the previous server, pass
`-BaseUrl https://www.zsharp.zombieos.com` while leaving `-InstallerBaseUrl`
at its default. Compile fresh installers rather than using
`-ReuseInstallersFrom` with previous binaries.

Standalone copies of previous installers still use their original default;
the runtime's explicit manifest handoff applies to runtime-managed updates.
Older installers that do not understand language-helper archives still need
the current installer once to install the 1.4 language bridges.

## Download to give users

Most Windows computers use:

```text
zsharp-installer-1.4.0.1-windows-x86_64.exe
```

Other available downloads are:

```text
zsharp-installer-1.4.0.1-windows-aarch64.exe
zsharp-installer-1.4.0.1-linux-x86_64
zsharp-installer-1.4.0.1-linux-aarch64
zsharp-setup-1.4.0.1-macos-x86_64.app.zip
zsharp-setup-1.4.0.1-macos-aarch64.app.zip
```

Windows users can double-click the matching `.exe` to open Z# Setup. It shows
install status and completion without a console. macOS users can unzip the
matching `.app.zip` and open **Z# Setup.app** in Finder. The underlying
installer remains available as a raw executable for scripted updates.

Linux users can launch the executable from a graphical file manager when the
desktop supports executable launch and Zenity is installed; it then shows
install, progress, and result dialogs. The terminal fallback is:

```text
chmod +x zsharp-installer-1.4.0.1-PLATFORM
./zsharp-installer-1.4.0.1-PLATFORM
```

Linux requires `curl` for HTTPS downloads and Zenity for graphical dialogs.
macOS includes the required downloader. These installers are not Authenticode-signed or Apple
notarized, so Windows SmartScreen or macOS Gatekeeper may show an unknown
publisher warning until official code-signing certificates are added.

ChromeOS users can try the matching Linux x86_64 or aarch64 download inside
the optional Linux development environment. ChromeOS has deprecated UI-based
installation of `.deb` files, so there is currently no supported no-terminal
installation path for the native ZVM on ChromeOS. This is not a native ChromeOS
installation, and graphical app/game compatibility has not been verified on
every Chromebook. Managed devices may disable the Linux environment or
terminal access.
Bundled Linux runtimes target glibc 2.17 or newer; musl-based distributions
need a separately built runtime.

## Installation behavior

The default locations are:

```text
Windows: %LOCALAPPDATA%\ZombieOS\ZSharp\bin\zsharp.exe
Linux:   ~/.local/bin/zsharp
macOS:   ~/.local/bin/zsharp
```

On Windows, the installer adds its bin folder to the current user's `PATH`.
The user must open a new terminal before the `zsharp` command becomes visible.
Starting with the 1.4.1.1 installer, Linux and macOS also save persistent
per-user PATH settings. Bash uses `.bashrc` and the applicable login profile;
existing or selected Zsh configurations and Fish configurations are supported
too. The installer maintains one marked block, preserves other settings, and
does not add duplicate PATH entries when a new terminal starts. Custom install
directories are supported as well.

Open a new terminal once after installation. An installer process cannot
change the environment of an already-open parent shell. After that, new
terminals load the saved PATH automatically; no repeated `export PATH` or
refresh command is needed.

For an existing installation made by an older installer, rerun the new
installer once to apply its PATH setup. An older installed updater does not
acquire new installer features just by downloading a newer ZVM. Automatic
background update checks leave shell profiles unchanged.

If a profile cannot be updated, installation still succeeds and prints a
`PATH warning` identifying the problem. The managed blocks start with
`# >>> Z# installer PATH >>>` and end with `# <<< Z# installer PATH <<<`.

After installation, the new ZVM runs `zsharp associate`. This registers
`.zapp` and `.zgame` for the current user. On Windows it also registers and
starts the single-instance Z# update tray agent for the current user. If an
older ZVM exists at the same location, it is preserved as
`zsharp.previous.exe` on Windows or `zsharp.previous` on Linux and macOS before
replacement.

Every successful installation or version update also creates or refreshes a
`Z# Hub` launcher on the current user's desktop. It opens the graphical Hub
without a terminal window. Project icons come from the optional `Icon` entry
in `project.zsettings`, with the official Z# logo as the fallback. Selecting
an icon or project name shows its version, playtime, and last-played time;
achievements are labeled **Coming soon**. If desktop integration is temporarily unavailable,
installation still succeeds and prints a repair command:

```text
zsharp hub shortcut
```

On a headless machine, set `ZSHARP_INSTALLER_SKIP_HUB_SHORTCUT=1` before
running the installer to intentionally omit the desktop launcher.

An interactive first-time installation then offers to open the official Z#
Test App download in the user's browser. The prompt is skipped for automatic,
quiet, and update-check runs. Declining it does not change the installation.

The bootstrap also installs itself beside the ZVM as `zsharp-installer`. On
Windows, the tray agent checks `update.js?v=INSTALLED_VERSION-windows` once
after it starts at sign-in and then once per hour. Its menu can also check
manually or exit the agent for the current sign-in session. When a genuinely
newer release exists, the tray notifies the user that installation is starting,
then the updater verifies `ZVM-LATEST.zip`, waits for the old ZVM process to
finish, and replaces only the ZVM installation. The new runtime refreshes the
associations and restarts the tray agent. Linux and macOS perform the same quiet
check when a standalone ZVM launches instead of running a tray process.

The version comparison uses all four numeric parts. A matching version does
nothing, and an older website manifest is refused rather than being treated as
an update. Concurrent checks share a lock. Registered applications, games,
package caches, and their data are outside runtime replacement and remain
intact. Opening an associated `.zapp` or `.zgame` from the desktop does not open
a terminal.

The `1.0.1.1` runtime cannot create a tray process that did not exist in its
code. Existing `1.0.1.1` users therefore need to run any Z# command once, or
run the `1.0.1.2` installer once, to receive this patch. From `1.0.1.2` onward,
the startup tray handles future Windows update checks automatically.

ZVM copies embedded in the Java/Maven artifact do not have this sibling
updater, so they stay pinned to the dependency version selected by the Java or
Minecraft project.

The installer also supports unattended and mirror-based use:

```text
zsharp-installer --yes
zsharp-installer --manifest https://mirror.example/update.js --yes
zsharp-installer --install-dir "custom/location"
```

## Official update endpoint

The bootstrap request is:

```text
https://zsharp.zombieos.com/update.js?v=0.0.0.0-windows
```

`0.0.0.0` means that no ZVM is installed yet. The runtime auto-updater should
send its installed four-part version instead, for example:

```text
https://zsharp.zombieos.com/update.js?v=1.4.0.0-windows
```

The query is retained for compatibility and cache separation. The server serves
the same static `update.js` manifest for each installed version, and the installer
performs the version comparison locally. The manifest contains the latest release:

```json
{
  "schema": 1,
  "latestVersion": "1.4.0.1",
  "download": {
    "url": "https://zsharp.zombieos.com/assets/download/ZVM-LATEST.zip",
    "sha256": "archive-sha256",
    "size": 1234567
  },
  "platforms": {
    "windows-x86_64": {
      "path": "runtimes/windows-x86_64/zsharp.exe",
      "sha256": "runtime-sha256",
      "size": 254464
    }
  }
}
```

When the versions match, the installer stops before downloading the archive.
When the available version is newer, it selects the entry for its operating
system and processor. When the available version is older, it refuses the
downgrade and leaves the installed ZVM unchanged.

The archive URL must use HTTPS. Every archive and platform entry carries a
64-character SHA-256 and exact positive size. The installer rejects unsupported
schemas, missing or unsafe archive paths, non-HTTPS URLs, encrypted or
compressed runtime entries, oversized downloads, size mismatches, and checksum
mismatches. `ZVM-LATEST.zip` deliberately stores its six runtime entries
without compression so the small bootstrap can extract them without another
software library.

## Uploading the download site

Release maintainers can prepare every local release artifact from the language
repository with:

```text
zsharp publish
```

This builds and tests the native runtime, packages the test game, creates the
native Windows archive, builds and signs the Java/Maven files, and generates
the installers, checksums, update manifest, and website upload ZIP. It never
pushes Git commits, creates tags, uploads a GitHub Release, changes the website,
or sends anything to Maven Central. The optional
`zsharp publish [repository]` form can be used outside the repository folder.

Game runtimes are built natively by the **Build native game runtimes** GitHub
workflow. Before the final local publishing pass, extract each downloaded
artifact into:

```text
%USERPROFILE%\Downloads\ZSharp Publishing\VERSION\Native Runtimes\PLATFORM
```

The command stages any runtime found there. If a current runtime is missing,
it leaves a readable `PUBLISHING-STATUS.txt` in the version folder and stops
before creating an incomplete cross-platform installer or Maven bundle. Run
the same command again after adding the missing artifacts.

The lower-level installer and website builder remains available as:

```text
powershell -File commands/build-installers.ps1 -Zig path/to/zig.exe
```

If the test app is not in the default Downloads project location, pass its
package explicitly with `-TestAppPackage path/to/ZSharp-Test-App.zapp`.

By default, the command keeps generated publishing files outside the source
repository and produces:

```text
%USERPROFILE%\Downloads\ZSharp Publishing\1.4.0.1\zsharp-download-site-1.4.0.1.zip
%USERPROFILE%\Downloads\ZSharp Publishing\1.4.0.1\zsharp-installer-1.4.0.1-PLATFORM
%USERPROFILE%\Downloads\ZSharp Publishing\1.4.0.1\zsharp-installer-1.4.0.1-SHA256SUMS.txt
%USERPROFILE%\Downloads\ZSharp Publishing\1.4.0.1\zsharp-update-1.4.0.1.js
```

The download-site ZIP contains the static `update.js` manifest,
`assets/download/ZVM-LATEST.zip`, the six installer downloads, and
`assets/download/ZSharp-Test-App.zapp` when a test app package was supplied or
found in the default Downloads project location. Extract its contents into the
root of the download website. `zsharp-update-1.4.0.1.js` is a second copy of
the same manifest for release records.

After publishing the files, test:

```text
https://zsharp.zombieos.com/update.js?v=1.4.0.0-windows
https://zsharp.zombieos.com/update.js?v=1.4.0.0-linux
https://zsharp.zombieos.com/update.js?v=1.4.0.0-macos
https://zsharp.zombieos.com/update.js?v=1.0.0.1-windows
https://zsharp.zombieos.com/assets/download/ZVM-LATEST.zip
```

All four update URLs should return the same valid JSON manifest, and the archive
URL should download `ZVM-LATEST.zip`. The installer itself decides whether the
installed version needs updating.

The website hostname must have a working DNS record and HTTPS certificate. The
installers report a download error until those are configured and this bundle
has been uploaded.
