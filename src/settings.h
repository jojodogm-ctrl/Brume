#pragma once

#include <array>
#include <set>
#include <string>
#include <string_view>

namespace brume::pref {

enum Section { general, search, appearance, privacy, permissions, passwords, performance,
               downloads, languages, accessibility, extensions, system, sections };

struct Category {
    const wchar_t* name;
    const wchar_t* description;
    const wchar_t* icon;
};

inline constexpr Category groups[] = {
    {L"Général",L"Choisis ce que Brume ouvre au démarrage et retrouve tes données.",L"\ue80f"},
    {L"Moteur de recherche",L"Le même moteur est utilisé sur l’accueil et dans la barre d’adresse.",L"\ue721"},
    {L"Apparence",L"Personnalise la fenêtre, le volet et la présentation des pages.",L"\ue790"},
    {L"Confidentialité",L"Contrôle les traces laissées sur cet appareil et le suivi par les sites.",L"\ue72e"},
    {L"Paramètres des sites",L"Définis ce que les pages peuvent faire. Recharge les sites après modification.",L"\ue774"},
    {L"Saisie automatique",L"Gère les propositions de remplissage et l’accès à tes coffres.",L"\ue8d7"},
    {L"Performances",L"Ajuste la mémoire consacrée aux onglets en arrière-plan.",L"\ue9d9"},
    {L"Téléchargements",L"Choisis où enregistrer les fichiers et comment suivre les transferts.",L"\ue896"},
    {L"Langues",L"Choisis la langue du moteur web et accède aux outils de rédaction.",L"\ue775"},
    {L"Accessibilité",L"Règle le confort de lecture, les gestes et les animations.",L"\ue776"},
    {L"Extensions",L"Découvre et gère les outils qui complètent Brume.",L"\uea86"},
    {L"Système",L"Options du moteur web et restauration des réglages de Brume.",L"\ue713"}
};
static_assert(std::size(groups)==sections);

enum Key {
    startup, home, openHome, importData, historyList, bookmarksList, engine,
    glass, density, compact, bookmarks, landscape, scheme,
    tracking, record, eraseHistory, cache, cookies, siteData,
    javascript, popup, mute, camera, microphone, location, notifications, clipboard,
    sensors, files, automaticDownloads, autoplay, localFonts, zoom, pinch, swipe,
    autofill, autosave, clearAutofill, clearPasswords, vaults,
    eco, limit, showRam, discard, folder, systemFolder, askPath, showDownloads, clearDownloads,
    language, translation, spelling, motion, statusBar, tools, dialogs, accelerator, reset, sitePermissions,
    autoUpdate, checkUpdate, defaultBrowser, googleSuggestions, hideSidebar, showImport, wallpaper,
    treeTabs, treeDepth, count
};

struct Item {
    Key key;
    Section group;
    const wchar_t* label;
    const wchar_t* hint;
    const wchar_t* choices = L"";
    int initial = 0;
    bool button() const { return !choices; }
    bool toggle() const { return choices && !*choices; }
};

inline constexpr auto engines = L"DuckDuckGo|Google|Bing|Qwant|Ecosia|Startpage|Brave Search|Yahoo";
inline constexpr auto permission = L"Selon le site|Bloquer";
inline constexpr Item items[] = {
    {defaultBrowser,general,L"Navigateur par défaut",L"Choisis Brume pour ouvrir les liens et les fichiers HTML ou PDF dans Windows.",nullptr},
    {startup,general,L"Au démarrage",L"Choisis les pages à retrouver en ouvrant Brume.",L"Reprendre la session|Nouvel onglet|Page d’accueil"},
    {home,general,L"Page d’accueil",L"Utiliser la page actuelle ou revenir à l’accueil de Brume.",nullptr},
    {openHome,general,L"Ouvrir l’accueil",L"Accède à ta page d’accueil avec Alt + Début.",nullptr},
    {importData,general,L"Importer mes données",L"Favoris, historique et onglets d’un autre navigateur.",nullptr},
    {historyList,general,L"Historique",L"Retrouve les pages visitées avec Ctrl + H.",nullptr},
    {bookmarksList,general,L"Favoris",L"Organise tes favoris et tes raccourcis.",nullptr},
    {engine,search,L"Moteur par défaut",L"Les adresses de sites s’ouvrent directement.",engines},
    {glass,appearance,L"Fond de la fenêtre",L"Choisis la transparence du cadre de Brume.",L"Opaque|Flouté|Transparent",1},
    {wallpaper,appearance,L"Fond de l’accueil",L"Logo Brume · Choisir une image ou une vidéo MP4.",nullptr},
    {landscape,appearance,L"Horloge et recherche",L"Afficher la date, l’heure et la recherche sur l’accueil."},
    {density,appearance,L"Taille de l’interface",L"Adapte le texte, les boutons et le volet.",L"90 %|100 %|115 %|130 %",1},
    {compact,appearance,L"Volet réduit",L"Afficher uniquement les icônes des onglets."},
    {hideSidebar,appearance,L"Masquer le volet",L"Utilise le bouton en haut à gauche pour le réafficher."},
    {treeTabs,appearance,L"Onglets en arborescence",L"Regrouper les liens sous leur onglet d’origine. Utilise le chevron pour replier une branche."},
    {treeDepth,appearance,L"Profondeur des branches",L"Limiter les niveaux créés par les nouveaux liens en mode arborescence.",L"1 niveau|2 niveaux|3 niveaux|5 niveaux|Sans limite",4},
    {bookmarks,appearance,L"Barre de favoris",L"Afficher les favoris sous la barre d’adresse.",L"",1},
    {showImport,appearance,L"Bouton d’importation",L"Afficher « Importer mes données » dans la barre de favoris.",L"",1},
    {scheme,appearance,L"Thème des sites",L"Couleur demandée aux sites compatibles.",L"Système|Clair|Sombre"},
    {tracking,privacy,L"Prévention du suivi",L"Le mode strict peut gêner le fonctionnement de certains sites.",L"Désactivée|Simple|Équilibrée|Stricte",2},
    {record,privacy,L"Enregistrer les visites",L"Ajouter les pages à l’historique de Brume. La session reste distincte.",L"",1},
    {googleSuggestions,privacy,L"Suggestions Google",L"Envoyer à Google les recherches en cours de saisie dans la barre d’adresse."},
    {eraseHistory,privacy,L"Effacer l’historique",L"Supprimer les visites de Brume et du moteur web.",nullptr},
    {cache,privacy,L"Vider le cache",L"Effacer les fichiers web temporaires conservés sur le disque.",nullptr},
    {cookies,privacy,L"Supprimer les cookies",L"Cette action peut déconnecter tes comptes.",nullptr},
    {siteData,privacy,L"Supprimer les données des sites",L"Cookies, stockage local, bases de données et données hors ligne.",nullptr},
    {sitePermissions,permissions,L"Autorisations enregistrées",L"Changer de microphone ou réinitialiser une décision pour un site.",nullptr},
    {javascript,permissions,L"JavaScript",L"Autoriser les scripts des pages web.",L"",1},
    {popup,permissions,L"Fenêtres ouvertes par un lien",L"Les ouvertures automatiques restent bloquées.",L"Nouvel onglet|Arrière-plan|Bloquer"},
    {mute,permissions,L"Couper le son des pages",L"Rendre silencieux tous les onglets web."},
    {camera,permissions,L"Caméra",L"Accès à la caméra de cet appareil.",permission},
    {microphone,permissions,L"Microphone",L"Choisis une entrée audio quand un site demande l’accès.",permission},
    {location,permissions,L"Position",L"Accès à ta localisation.",permission},
    {notifications,permissions,L"Notifications",L"Demandes de notifications des sites.",permission},
    {clipboard,permissions,L"Presse-papiers",L"Lecture du contenu copié.",permission},
    {sensors,permissions,L"Capteurs",L"Accès aux capteurs de mouvement et d’orientation.",permission},
    {files,permissions,L"Fichiers locaux",L"Demandes de lecture et d’écriture de fichiers.",permission},
    {automaticDownloads,permissions,L"Téléchargements multiples",L"Demandes de transferts automatiques en série.",permission},
    {autoplay,permissions,L"Lecture automatique",L"Demandes d’autorisation de lecture des médias.",permission},
    {localFonts,permissions,L"Polices locales",L"Accès à la liste des polices de cet ordinateur.",permission},
    {autofill,passwords,L"Remplissage des formulaires",L"Autoriser le moteur à proposer les informations enregistrées.",L"",1},
    {autosave,passwords,L"Enregistrement des mots de passe",L"Autoriser WebView2 à proposer de sauvegarder les identifiants."},
    {clearAutofill,passwords,L"Effacer les données de formulaire",L"Supprimer les informations de saisie du profil web.",nullptr},
    {clearPasswords,passwords,L"Effacer les mots de passe enregistrés",L"Uniquement ceux du moteur web. Les coffres des extensions sont conservés.",nullptr},
    {vaults,passwords,L"Gestionnaires de mots de passe",L"Retrouve Bitwarden et Bitdefender SecurePass.",nullptr},
    {eco,performance,L"Mode Éco",L"Réduire la mémoire des pages inactives ou masquées.",L"",1},
    {limit,performance,L"Onglets gardés en mémoire",L"Les pages protégées peuvent dépasser cette limite.",L"1 page|2 pages|3 pages|4 pages|5 pages|6 pages|7 pages|8 pages|9 pages|10 pages|11 pages|12 pages"},
    {showRam,performance,L"Consommation de mémoire",L"Afficher la RAM utilisée en bas du volet."},
    {discard,performance,L"Libérer de la mémoire",L"Décharger les onglets inactifs non protégés.",nullptr},
    {folder,downloads,L"Dossier de destination",L"Choisir le dossier des nouveaux téléchargements.",nullptr},
    {systemFolder,downloads,L"Utiliser le dossier de Windows",L"Rétablir le dossier Téléchargements par défaut.",nullptr},
    {askPath,downloads,L"Demander où enregistrer",L"Choisir le nom et le dossier avant chaque téléchargement.",L"",1},
    {showDownloads,downloads,L"Afficher le menu au démarrage d’un transfert",L"Voir la progression dès le début du téléchargement.",L"",1},
    {clearDownloads,downloads,L"Effacer la liste des téléchargements",L"Les fichiers restent sur le disque.",nullptr},
    {language,languages,L"Langue du moteur web",L"Prend effet au redémarrage. L’interface de Brume reste en français.",L"Système|Français|English|Deutsch|Español|Italiano|Português|Nederlands"},
    {translation,languages,L"Traduction des pages",L"Choisis la langue cible et les langues à traduire automatiquement sur cet appareil.",nullptr},
    {spelling,languages,L"Correction avec LanguageTool",L"Accéder à la fiche du correcteur d’orthographe.",nullptr},
    {zoom,accessibility,L"Zoom par défaut",L"Ctrl + 0 rétablit ce niveau de zoom.",L"75 %|80 %|90 %|100 %|110 %|125 %|150 %|175 %|200 %",3},
    {motion,accessibility,L"Animations de l’interface",L"Respecter aussi la préférence de réduction des animations de Windows.",L"",1},
    {pinch,accessibility,L"Zoom tactile",L"Pincer avec deux doigts pour agrandir les pages.",L"",1},
    {swipe,accessibility,L"Navigation par balayage",L"Balayer pour revenir en arrière ou avancer.",L"",1},
    {statusBar,accessibility,L"Aperçu des liens",L"Afficher la destination au survol d’un lien dans la page.",L"",1},
    {checkUpdate,system,L"Mises à jour de Brume",L"Vérifier la dernière version de Brume.",nullptr},
    {autoUpdate,system,L"Téléchargement automatique",L"Rechercher les versions stables sur GitHub et confirmer avant installation.",L"",1},
    {tools,system,L"Outils de développement",L"Autoriser l’accès aux outils depuis les pages web.",L"",1},
    {dialogs,system,L"Boîtes de dialogue des pages",L"Afficher les alertes et demandes de confirmation JavaScript.",L"",1},
    {accelerator,system,L"Raccourcis du moteur web",L"Activer les combinaisons par défaut de WebView2.",L"",1},
    {reset,system,L"Rétablir les paramètres par défaut",L"Conserve tes onglets actuels, tes favoris, tes fichiers et tes extensions.",nullptr}
};
inline constexpr Key permissionKeys[] = {microphone,camera,location,notifications,sensors,clipboard,
                                         automaticDownloads,files,autoplay,localFonts};
static_assert(std::size(items)==count);
static_assert([] {
    std::array<bool,count> used{};
    for (auto& item : items) {
        if (used[item.key]) return false;
        used[item.key] = true;
    }
    return true;
}());

inline const Item& info(Key key) {
    for (const auto& item : items) if (item.key==key) return item;
    return items[0];
}

inline std::wstring choice(std::wstring_view list, int index) {
    for (int i=0; i<index; ++i) {
        auto split = list.find(L'|');
        if (split==list.npos) return {};
        list.remove_prefix(split+1);
    }
    return std::wstring(list.substr(0,list.find(L'|')));
}

inline constexpr int zoomLevels[] = {75,80,90,100,110,125,150,175,200};
inline constexpr const wchar_t* locales[] = {L"",L"fr-FR",L"en-US",L"de-DE",L"es-ES",L"it-IT",L"pt-PT",L"nl-NL"};

struct Preferences {
    std::array<int,count> value{};
    std::wstring homepage, destination, wallpaper;
    std::wstring translateTo = L"fr";
    std::set<std::wstring> autoTranslate, skipTranslation;
    int sidebarWidth = 0, playerHeight = 0, mediaVolume = -1;
    Preferences() { for (auto& item : items) value[item.key]=item.initial; }
    int& operator[](Key key) { return value[key]; }
    int operator[](Key key) const { return value[key]; }
    double defaultZoom() const { return zoomLevels[value[zoom]] / 100.; }
};
}
