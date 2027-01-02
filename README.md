# Brume

Brume is a Windows browser built with C++20, Win32 and Microsoft Edge WebView2. It has a French interface, a vertical tab strip, pinned sites, a media player and a catalog of optional extensions. Background tabs can release their WebView while keeping their place in the sidebar.

[User guide](GUIDE.md) · [Windows releases](https://github.com/jojodogm-ctrl/Brume/releases)

## Build on Windows

Use 64-bit Windows 11 with the WebView2 Evergreen runtime, Windows SDK 10.0.26100.0 or later, a recent x64 MinGW-w64 UCRT toolchain, Windows PowerShell, curl and tar. To build the installer, install Inno Setup 6.7.3.

```powershell
.\build.ps1 -Compiler 'C:\path\to\mingw64\bin\g++.exe' -Test
.\installer.ps1
```

Omit `-Compiler` if g++ is on PATH. The installer script also accepts `-Compiler` for a custom path to ISCC.exe. Keep the executable, loader, notices, `PDF`, `Translation` and `Extensions` together in `dist`. The installer is written to `.deps\installer\Brume-Setup-x64.exe`.

The build checks SHA-256 digests before unpacking dependencies. Chrome Web Store links can return newer versions. If a digest changes, review the new package, manifest and integration before updating the pin. The installer script verifies the Microsoft signature on the WebView2 bootstrapper.

## Windows releases

Set `VERSION` to a three-part numeric version, commit the change, then push the matching tag (for example `v1.1.0`). The Windows workflow checks the tag, builds and tests the browser, and keeps the installer and checksum in the `windows-setup` artifact for two days. A manual run on a branch validates the build without uploading a package.

Download the artifact from the successful tag run and verify the installer against its SHA-256 checksum. Publish both files in a stable GitHub release for that tag using the repository owner's personal account.

Brume checks this repository's latest stable release after startup and every six hours. It downloads newer Windows installers to the user's local profile, checks the exact asset URL, byte count and GitHub-provided SHA-256 digest, and asks before closing the browser. The browser checks the digest again before starting setup. This relies on GitHub and the repository's release permissions. The digest is not a publisher signature.

## Tests

The test harness uses temporary profiles and a local HTTP server. It exercises session restore, importers, controller lifetime, page loading, pinned tabs, extensions, downloads, keyboard shortcuts and window layout. Set `$env:BRUME_HTTPS_TEST = '1'` to include live website checks and a local translation with a language model download. These tests do not sign into personal accounts.

The sign-in test uses two origins to exercise popup redirection, return messages, cancellation, background tabs and opener isolation. The media test uses an in-memory video stream to check previews, pause, resume, volume and track changes without a subscription or external account.

The optional `-BenchmarkMsn` switch runs a separate online memory benchmark. Test output, native dependencies, browser profiles and build products stay outside the source tree tracked by Git.

## Dependencies

Brume uses the WebView2 SDK, Windows SQLite, yyjson and LZ4. Page translation uses [Bergamot Translator 0.4.9](https://www.npmjs.com/package/@browsermt/bergamot-translator/v/0.4.9) ([source](https://github.com/browsermt/bergamot-translator), MPL 2.0) in an isolated WebView2 profile. The build pins the engine and model registry. The engine verifies language files against the registry before caching them. The local PDF editor uses the [PDF.js viewer](https://github.com/mozilla/pdf.js) with its license and resources in `PDF`. Third-party extensions retain their own licenses. The scripts in `src` adapt selected extension interfaces for WebView2. The browser only enables catalog extensions when the user installs them.
