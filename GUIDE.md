# Using Brume

## Getting started

Close running copies of Brume and run the Windows installer. Open Brume from the Start menu. Setup installs for the current Windows user and downloads Microsoft Edge WebView2 if it is missing. An existing desktop shortcut keeps its original target.

The interface is in French. Open **Paramètres** from the three-dot menu to change the search engine, appearance, startup behavior, downloads and site permissions. DuckDuckGo is the initial search provider.

## Tabs and bookmarks

Press Ctrl+L to enter a web address or search. Ctrl+T opens a tab, Ctrl+W closes it, and Ctrl+Shift+T reopens a closed tab. Ctrl+D pins or unpins the current site. A dot under a pinned site means its tab is open. Click a pin again to return to the same tab.

Use Ctrl+Shift+O for bookmarks, Ctrl+H for history and Ctrl+J for downloads. Drag a completed download to the desktop to copy it. Use **Importer mes données** to review bookmarks, history and open tabs from a supported profile before importing. Sign in to sites separately.

## Extensions and memory

Open **Paramètres → Extensions** to review and install individual extensions. Some browser APIs and sign-in flows depend on WebView2. For SecurePass, select **Connectez-vous avec Bitdefender** to open the provider's sign-in page.

Use the leaf at the bottom of the sidebar to adjust memory use. Brume can unload inactive tabs. A discarded page reloads when selected. Keep important pages open and save edits before closing the browser.

## Updates

Open **Paramètres → Système → Mises à jour de Brume** to check manually. A mint arrow appears in the toolbar when an update is ready. Click it and confirm to save the session, close the browser and start setup. Updates target the folder containing the running copy, including portable copies. Disable **Téléchargement automatique** to switch to manual checks.

## Local profile

Brume keeps settings, session state, history, bookmarks and WebView2 data under `%LOCALAPPDATA%\Brume`. Close Brume before making a backup. Keep this folder private. Uninstalling the application leaves the profile in place.
