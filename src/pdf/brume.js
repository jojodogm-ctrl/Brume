document.addEventListener("webviewerloaded", () => {
    PDFViewerApplicationOptions.setAll({
        defaultUrl: "",
        disablePreferences: true,
        localeProperties: {lang: "fr"},
        enableScripting: false,
        enableHighlightFloatingButton: true,
        enableSignatureEditor: true,
        enableComment: true,
        externalLinkTarget: PDFViewerApplicationConstants.LinkTarget.BLANK,
    });
});

function showError(message) {
    const error = document.createElement("p");
    error.id = "pdfError";
    error.role = "alert";
    error.textContent = message;
    document.getElementById("viewerContainer").replaceChildren(error);
}

chrome.webview.addEventListener("message", async event => {
    if (event.data !== "pdf") return;
    try {
        const app = PDFViewerApplication;
        const file = await event.additionalObjects[0].getFile();
        await app.initializedPromise;
        // The generic viewer falls back to downloading the original if saving fails.
        let saving = false;
        let revision = 0;
        app.save = app.download = async () => {
            if (saving) return;
            saving = true;
            const snapshot = revision;
            try {
                const pdf = app.pdfDocument;
                pdf.annotationStorage.resetModified();
                const bytes = await (pdf.annotationStorage.size ? pdf.saveDocument() : pdf.getData());
                const link = document.createElement("a");
                link.href = URL.createObjectURL(new Blob([bytes], {type: "application/pdf"}));
                link.download = file.name;
                if (revision === snapshot) chrome.webview.postMessage("pdfSave:" + link.href);
                link.click();
                setTimeout(() => URL.revokeObjectURL(link.href), 60000);
            } catch {
                chrome.webview.postMessage("pdfSaveError");
            } finally {
                saving = false;
            }
        };
        app.eventBus.on("documentinit", () => {
            const storage = app.pdfDocument.annotationStorage;
            const modified = storage.onSetModified;
            storage.onSetModified = () => {
                modified();
                ++revision;
                chrome.webview.postMessage("edited");
            };
        });
        await app.open({url: URL.createObjectURL(file), originalUrl: encodeURIComponent(file.name)});
    } catch {
        showError("Impossible de lire ce PDF. Vérifie que le fichier est accessible et en bon état.");
    }
});

// Keep one document per tab, including when a file is dropped over the viewer.
window.addEventListener("drop", event => {
    if (event.dataTransfer.files[0]?.type !== "application/pdf") return;
    event.preventDefault();
    event.stopPropagation();
}, true);
