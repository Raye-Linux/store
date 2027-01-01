// SPDX-License-Identifier: GPL-3.0-or-later
// "Uninstall X?", for the app's page and the Library. An app that is
// open is closed first, and the question says so.
import QtQuick

ConfirmDialog {
    id: dialog
    property var app: null
    property bool running: false

    function ask(what) {
        app = what
        running = installer.isRunning(what)
        open()
    }

    title: app ? i18n("Uninstall %1?", app.name) : ""
    message: question + leaves
    readonly property string question: running && app
             ? i18n("%1 is open. It will be closed, then removed from this PC with what only it needed. Your own files are kept.", app.name)
             : i18n("It will be removed from this PC, with what only it needed. Your own files are kept.")
    // only a Windows program leaves files of its own behind
    readonly property string leaves: app && app.source === "windows"
             ? "\n\n" + i18n("What it leaves, such as saved games, stays on this PC: where it was, or in the Trash until that is emptied.") : ""
    actionText: running ? i18n("Close and uninstall") : i18n("Uninstall")
    onAccepted: {
        if (running)
            installer.closeAndUninstall(app)
        else
            installer.uninstall(app)
    }
}
