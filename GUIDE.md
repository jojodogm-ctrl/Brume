# Using Brume

## Getting started

Close running copies of Brume and run the Windows installer. Open Brume from the Start menu. Setup installs for the current Windows user and downloads Microsoft Edge WebView2 if it is missing. An existing desktop shortcut keeps its original target.

The interface is in French. Open **Paramètres** from the three-dot menu to change the search engine, appearance, startup behavior, downloads and site permissions. DuckDuckGo is the initial search provider.

To use Brume as your default browser, open **Paramètres → Général → Navigateur par défaut** and choose Brume in Windows. The button also registers a portable copy. Windows can send HTTP and HTTPS links and local HTML files to a running instance. Local documents are excluded from session restore.

## Local PDFs

Press Ctrl+O or choose **Ouvrir un PDF ou une page HTML…** from the main menu. You can also click a PDF in Downloads. The folder icon still shows its location. To open PDFs by double-clicking in Windows, go to **Paramètres → Général → Navigateur par défaut**, select **.pdf** and choose Brume. You can keep your current default for web links.

Select text to highlight it, or use the PDF toolbar to add text, drawings, images, comments or a signature. Ctrl+S opens Save As and suggests a copy next to the original. The editor works offline and does not run scripts embedded in PDFs. Local PDFs do not reopen with the browser session.

## Keep several pages on screen

For a video above a guide, open the video and use Ctrl+O to open the local HTML guide. Select the video again, then drag the guide tab to the bottom edge of the video. You can also right-click the guide tab and choose **Afficher en dessous**. Drop at the top, left or right edge to choose another position. Repeat with other tabs or pinned sites to add more pages.

Each page keeps the full viewport and its own zoom. The divider changes how much of each page is visible. Drag it to resize the visible regions or double-click to equalize them. Click a page to use its address, navigation controls and keyboard shortcuts. To reach a clipped edge, drag the divider with the right mouse button to pan the active page, or right-click its tab to show the opposite edge.

The colored marks in the sidebar identify grouped tabs. Right-click a grouped tab to change orientation, swap positions, remove it from the group or choose **Quitter la vue partagée**. Leaving the view keeps the tabs open. One group is available per window. Choosing an unrelated tab hides the group until you return to one of its members. Brume does not restore the layout on restart.

## Translate a page

Click the translation icon at the right of the address bar. Check the detected language in **De**, choose a language in **Vers**, then select **Traduire**. Use **Afficher l’original** to undo the translation without reloading. The button also works with local HTML documents.

Choose **Toujours traduire** for automatic translation from a language. **Jamais automatiquement sur ce site** exempts the current host. Manage the target language, automatic rules and site exceptions under **Paramètres → Langues → Traduction des pages**.

Brume downloads language files from the Bergamot model repository on first use and caches them for reuse. English acts as the intermediate language for pairs without a direct model. The translation runs on the device. Page text stays local. The translator processes text in the main document, including later additions. It skips editable fields, code, images, embedded frames and text marked as excluded from translation. Mixed-language pages may need a manual source selection.

## New tab background

Use the pencil in the lower right of an empty tab or open **Paramètres → Apparence → Fond de l’accueil**. Choose a local PNG, JPEG, BMP or MP4. Brume saves the file location, so keep the original in place. Choose **Fond Brume** to restore the soft gray logo. **Horloge et recherche** toggles the clock and search box independently.

MP4 backgrounds loop silently while the new tab is visible. Brume pauses them when you switch pages, open settings or minimize the window. Playback uses the video codecs available in Windows. With animations disabled, the first frame stays still.

## Tabs and bookmarks

Drag a web link into the left sidebar to open it in a new active tab. When the source is a linked image, Brume uses the link destination. Dropping a tab that is already in the sidebar still reorders it.

Right-click the bookmarks bar below the address field and choose **Nouveau dossier**. Type a name and press Enter to save or Escape to cancel. Right-click a folder to rename it, add the current page or remove the folder while keeping its bookmarks. Click a folder to open its list. Drag a tab or a pinned tile onto a folder, or right-click a bookmark and choose **Déplacer vers**. To take a bookmark out of its folder, open the bookmarks view with Ctrl+Shift+O and select **Déplacer vers → Sans dossier** from its context menu. Ctrl+Shift+B toggles the bar.

Drag a tab or an open shortcut tile outside the window and release to move the live page to a new window on that screen. Press Escape to cancel. Brume keeps the original shortcut. Wait for a pending sign-in, download or tab startup to finish before moving it. Windows share your profile. When an update restarts Brume, the open pages return together in one window.

Pages fade in as their first content becomes available. When switching or closing tabs, Brume blends the previous view into the next page. The outgoing frame is held in memory only for the transition. Extension cards and import previews have their own loading placeholders. Turn off animations in Brume or Windows for instant transitions.

Drag the divider at the right edge of the sidebar. The page resizes as you drag. Drag the divider to the left to fold the sidebar, or double-click it to restore automatic sizing. Brume remembers the preferred width and limits it when the window is narrow.

The second button at the top left hides the entire sidebar. Click it again or press Ctrl+B to restore the previous width or icon view. You can also change this in Appearance. Right-click the import button on the bookmarks bar to remove it. Appearance lets you restore it, and Ctrl+Shift+I opens the importer directly.

Press Ctrl+L to enter a web address or search. Ctrl+T opens a tab, Ctrl+W closes it, and Ctrl+Shift+T reopens a closed tab. Ctrl+D pins or unpins the current site. A dot under a pinned site means its tab is open. Click a pin again to return to the same tab.

Click the address bar to see up to three suggestions from recent searches, pins, bookmarks, open tabs and visited sites. Try partial words in any order. Typing can select the rest of a matching domain. Keep typing to replace the selected part. Use the arrow keys and Enter to open a result, Tab to fill the bar or Escape to cancel. The keyboard selection stays active until you move the pointer. Disabling history hides past searches and visits from suggestions.

Suggestions are local by default. Turn on Google suggestions in the privacy settings to send partial search phrases to Google after a short pause. Brume keeps the search engine you selected for submitted searches.

Use Ctrl+Shift+O for bookmarks, Ctrl+H for history and Ctrl+J for downloads. Drag a completed download to the desktop to copy it. Use **Importer mes données** to review bookmarks, history and open tabs from a supported profile before importing. Sign in to sites separately.

New profiles open the Windows Save As dialog for each download. To choose the file name and folder on an existing profile, enable **Paramètres → Téléchargements → Demander où enregistrer**. Turn it off to save directly to your download folder.

WebView2 can ask you to review a file after all the bytes have arrived. Press Ctrl+J and click a pending download to reopen its details and review any warnings. The cross on the right cancels the download. A file is ready to copy once the download has finished.

When importing from Brave, select the profile you use. Brume also detects Beta and Nightly profiles. Bookmarks keep their original order and you can search by folder name in the bookmarks view. If the main bookmarks file cannot be read, the preview tells you when it uses a backup. History keeps the latest visit to each address. If Brave is writing its history database, close it and repeat the import. Repeating an import skips duplicate entries.

## Tree tabs

Turn on **Paramètres → Apparence → Onglets en arborescence** to group links under the page that opened them. The default is a flat list. Ctrl+T still creates a top-level tab. **Profondeur des branches** limits nesting for new links. Right-click a link and choose **Ouvrir dans un onglet enfant** to save it in the background without loading the page yet.

Click a chevron to fold or expand a branch. The number beside a folded tab counts the pages inside it. Folding keeps the current page on screen. Switching to a hidden child with the keyboard reveals its parents. The compact icon view shows all tabs. Restoring a session keeps the branches and their folded state.

Drag a branch onto the middle of a row to nest it, or to the top or bottom edge to place it beside that branch. Choose **Sortir de la branche** to move a subtree to the top level. Detaching a tab into another window moves just that page. Its children stay together in the original window.

Closing a single parent keeps its children. The context menu can close the whole branch or unload inactive pages while retaining their places. Unloading skips the current page, active media, downloads, edited forms, sign-in windows and tabs marked to stay in memory.

## Background playback

The mini player appears above the sidebar footer for the main YouTube player and music services such as YouTube Music, Spotify and Deezer. On other sites, Brume looks for sustained audio and music details or playback controls that identify a track. A background video or notification alone cannot open the player. Sites that provide no track information may be left out.

Click the preview to return to its tab, drag the volume bar or use the mouse wheel, and use the center button to pause or resume. When the site supports seeking, click the playback bar or drag it to preview a time and release to jump there. Skip buttons depend on the page's playback controls. The compact sidebar keeps the play button.

Brume saves the last volume set in the mini player, including zero, and applies it to new playback sessions after a restart. Adjustments to an individual site's own controls leave the saved level unchanged.

Music keeps the controls when a video starts in another tab. Click the second preview to visit that tab. Paused sessions stay accessible for up to ten minutes. Closing the card leaves playback running. The picture stays fixed for each YouTube video or song. Brume uses the video thumbnail or album art when available and falls back to the site icon. Protected content still requires support from the provider and WebView2.

On YouTube, hovering over a thumbnail does not open the player. On YouTube Music, Spotify and Deezer, the playlist opens on upcoming songs. Scroll up to replay an earlier track or down to request more tracks. Click a song to play it in the background. The header shows the playlist name when available. Some services only expose tracks while their queue or playlist is open. Use **Afficher la playlist** when offered, or open the queue on the site.

You can keep YouTube Music in a pinned site and use the same controls while browsing another tab. The mini player skips the recommendations below the queue and filters duplicate rows. This only affects the preview. Your saved playlist stays unchanged.

The player holds its size while the queue refreshes. Scroll above the list to adjust the volume. Drag the top handle to reveal or hide controls and tracks gradually. Brume remembers the height when you release the handle. Double-click it to let the player shrink automatically when tabs need more room.

Drag the cover or title outside Brume to place the player on another screen. You can also pull the top handle sideways. In icon mode, drag the play button. The floating player keeps its size and stays above other windows even when Brume is minimized. Move it by its top handle, cover or title. Drop it back inside Brume or close the floating window to return it to the sidebar without interrupting playback. This also restores a hidden sidebar.

## Microphone

When a site asks to record audio, check its address, choose an input and select **Autoriser** or **Bloquer**. Brume remembers the decision for that site. **Annuler** dismisses the request without saving a decision. If the selected input is unavailable, choose another one before recording.

To switch inputs, go to **Paramètres → Autorisations → Autorisations enregistrées**, select the site's microphone permission and choose **Changer de microphone**. Restart the recording or reload the page. A site that explicitly requests a specific device keeps its own selection. Embedded frames can use the standard browser permission prompt.

## Signing in with another site

Allow user-initiated windows in the permissions settings. Brume keeps the originating tab alive while the sign-in tab is connected. The provider can return the result and close its window. Restrictions set by the provider, including opener isolation, still apply.

To finish signing in to a Windows app, keep the return page in the active tab. When prompted, check the app name and choose **Open** to continue or **Cancel** to stay in Brume. If the app does not open, check its link association in Windows settings and try the site's return link again.

## Extensions and memory

The puzzle button lists all active extensions, including icons that no longer fit in the toolbar. Click a name to open the extension or its pin to change visibility. The header hides or restores all icons without disabling anything. The footer opens the store. With no active extensions the puzzle opens the store directly.

Open **Paramètres → Extensions** to review and install individual extensions. Some browser APIs and sign-in flows depend on WebView2. For SecurePass, select **Connectez-vous avec Bitdefender** to open the provider's sign-in page.

[I still don't care about cookies](https://github.com/OhMyGuus/I-Still-Dont-Care-About-Cookies) hides supported cookie banners and lets you exclude individual sites. Hiding a banner does not guarantee that cookies are rejected. Consent-O-Matic remains a separate option for applying consent preferences.

After installing or enabling a password manager, reload the login page and unlock the vault. The extension controls which entries match the site and whether it fills on page load. Check the [Bitwarden autofill settings](https://bitwarden.com/help/auto-fill-browser/) or the [SecurePass autofill guide](https://www.bitdefender.com/consumer/support/answer/109265/) for the provider's options.

Use the leaf at the bottom of the sidebar to adjust memory use. Brume can unload inactive tabs. A discarded page reloads when selected. Keep important pages open and save edits before closing the browser.

## Updates

Open **Paramètres → Système → Mises à jour de Brume** to check manually. An arrow appears in the toolbar when an update is ready. Click it to check for a newer stable release before confirming installation. Brume replaces an outdated download and goes straight to the latest version, even if you missed several updates. Confirm to save the session, close the browser and start setup. Updates target the folder containing the running copy, including portable copies. Disable **Téléchargement automatique** to switch to manual checks.

Brume downloads the full Windows package. Setup shows both versions and offers **Mettre à jour** when it finds an older copy. It compares file contents and only writes changed or missing program files. Existing shortcuts and the browser profile stay in place. Run the same version again to repair damaged or missing files.

## Local profile

Brume keeps settings, session state, history, bookmarks and WebView2 data under `%LOCALAPPDATA%\Brume`. Close Brume before making a backup. Keep this folder private. Uninstalling the application leaves the profile in place.

Brume skips recognizable sign-in callbacks, password reset tokens and signed URLs when building its history, suggestions and session. The live page still receives the full link. Older session entries containing these parameters reopen at the site root. Some sites use custom link formats that Brume cannot identify. Ordinary browsing metadata remains readable by your Windows account.

**Paramètres → Confidentialité → Effacer l’historique** clears visits from Brume and WebView2, including imported visits. Turning off history recording only affects future Brume history. Existing bookmarks, cookies, site storage and extension vaults have separate controls. Brume hides recognized sensitive entries in older libraries without rewriting the entire database.
