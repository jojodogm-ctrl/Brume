#pragma once

#include "window.h"

namespace brume {

struct Product {
    Action install;
    const char* folder;
    const wchar_t* name;
    const wchar_t* category;
    const wchar_t* first;
    const wchar_t* second;
    const wchar_t* access;
    DWORD color;
    const wchar_t* id = nullptr;
};

inline constexpr Product products[] = {
    {Action::installDark, "DarkReader", L"Dark Reader", L"Confort visuel",
     L"Assombris les pages claires et", L"règle le contraste site par site.",
     L"Peut lire et modifier les pages pour appliquer le thème sombre.", 0xffffb578},
    {Action::installVolume, "Volume", L"Volume Brume", L"Audio",
     L"Règle le volume des lecteurs de", L"chaque onglet de 0 à 100 %.",
     L"Agit sur les lecteurs audio et vidéo des pages web. Les niveaux restent dans cette session.", 0xffc1a6ff},
    {Action::installLite, "uBOL", L"uBlock Origin Lite", L"Blocage de contenu",
     L"Bloque les publicités et les", L"traqueurs avec des listes de filtres.",
     L"Peut filtrer les requêtes des sites visités et modifier leur affichage.", 0xfffd948e},
    {Action::installSponsor, "SponsorBlock", L"SponsorBlock", L"YouTube",
     L"Saute les séquences sponsorisées", L"repérées par la communauté.",
     L"Consulte le service SponsorBlock pour trouver les segments des vidéos YouTube.", 0xff8cdba9},
    {Action::installSpeed, "VideoSpeed", L"Video Speed Controller", L"Lecture vidéo",
     L"Accélère ou ralentis les vidéos", L"avec le panneau ou les raccourcis.",
     L"Peut lire et modifier les pages pour contrôler leurs lecteurs vidéo.", 0xffffc98a},
    {Action::installPrivacy, "PrivacyBadger", L"Privacy Badger", L"Vie privée",
     L"Limite le pistage entre les sites", L"en bloquant les traqueurs tiers.",
     L"Peut consulter les onglets, filtrer les requêtes et gérer des réglages de confidentialité.", 0xffeda66c},
    {Action::installBitwarden, "Bitwarden", L"Bitwarden", L"Mots de passe",
     L"Retrouve tes identifiants dans", L"ton coffre Bitwarden.",
     L"Peut lire et remplir les formulaires des pages. Nécessite un compte Bitwarden.", 0xff84b6ff},
    {Action::installSecurePass, "SecurePass", L"SecurePass", L"Bitdefender",
     L"Accède à ton coffre et gère tes", L"mots de passe Bitdefender.",
     L"Peut lire et remplir les formulaires des pages. Nécessite un compte Bitdefender.", 0xffef929d},
    {Action::installClassic, "uBO", L"uBlock Origin", L"Version classique",
     L"Personnalise tes filtres avec la", L"version avancée du bloqueur.",
     L"Peut lire et modifier les pages et filtrer leurs requêtes. Requiert la prise en charge de Manifest V2.", 0xffee8e90},
    {Action::installCapture, "GoFullPage", L"GoFullPage", L"Capture",
     L"Enregistre toute la page en PNG,", L"même au-delà de l’écran.",
     L"Brume réalise la capture de la page à ta demande. Le module peut accéder à la page active.", 0xff8adbc9},
    {Action::installDeepL, "DeepL", L"DeepL", L"Traduction",
     L"Traduis une sélection ou une", L"page dans une autre langue.",
     L"Peut lire les pages, accéder aux cookies autorisés et envoyer du texte à DeepL. Certaines fonctions sont payantes.", 0xff93c8ff},
    {Action::installPip, "PictureInPicture", L"Picture-in-Picture", L"Vidéo",
     L"Détache une vidéo dans une", L"fenêtre au-dessus des autres.",
     L"Peut lire et modifier les pages pour repérer les lecteurs vidéo compatibles.", 0xffc2b9ff,L"hkgfoiooedgoejojocmhlaklaeopbecg"},
    {Action::installLanguage, "LanguageTool", L"LanguageTool", L"Rédaction",
     L"Vérifie orthographe et accords", L"pendant la saisie.",
     L"Peut lire le contenu des pages et transmettre le texte saisi à LanguageTool pour correction.", 0xff92d4ff},
    {Action::installShazam, "Shazam", L"Shazam", L"Musique",
     L"Identifie un morceau au micro", L"via Shazam sur le Web.",
     L"L’extension demande le son de l’onglet. Si le moteur le refuse, ouvre Shazam sur le Web et autorise le micro pour identifier un titre.", 0xff88c1ff,L"mmioliijnhnoblpgimnlajmefafdfilb"},
    {Action::installDislike, "ReturnDislike", L"Return YouTube Dislike", L"YouTube",
     L"Affiche une estimation du", L"nombre de pouces rouges.",
     L"Peut lire et modifier YouTube et consulter le service Return YouTube Dislike.", 0xfffb9b92},
    {Action::installKeepa, "Keepa", L"Keepa", L"Shopping",
     L"Suis l’évolution des prix Amazon", L"et crée des alertes de baisse.",
     L"Accède aux pages, cookies et requêtes des sites Amazon et Keepa pris en charge.", 0xffffc087},
    {Action::installSingle, "SingleFile", L"SingleFile", L"Lecture hors ligne",
     L"Conserve une page complète", L"dans un seul fichier HTML.",
     L"Peut lire les pages, consulter les onglets et télécharger des fichiers pour enregistrer les contenus.", 0xff98e3be},
    {Action::installConsent, "Consent", L"Consent-O-Matic", L"Vie privée",
     L"Répond aux bandeaux de cookies", L"selon tes choix de consentement.",
     L"Peut lire les pages et répondre automatiquement aux bandeaux compatibles. Vérifie tes choix dans ses options.", 0xffb3e4cb},
    {Action::installCookies, "CookieBanners", L"I still don't care about cookies", L"Vie privée",
     L"Masque les bandeaux de cookies.", L"Gère les exceptions par site.",
     L"Peut lire et modifier les pages et filtrer leurs requêtes. Masquer un bandeau ne garantit pas le refus des cookies.", 0xffffce9c}
};

}
