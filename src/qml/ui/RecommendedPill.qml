// SPDX-License-Identifier: GPL-3.0-or-later
// A small accent pill: "Recommended", under the apps Raye recommends.
import QtQuick

Rectangle {
    id: pill

    implicitWidth: label.implicitWidth + 2 * Theme.s3
    implicitHeight: label.implicitHeight + 4
    radius: height / 2
    color: Qt.alpha(Theme.accent, Theme.night ? 0.24 : 0.14)
    Accessible.role: Accessible.StaticText
    Accessible.name: label.text

    Text {
        id: label
        anchors.centerIn: parent
        text: i18nc("@info badge under an app Raye recommends", "Recommended")
        font: Theme.captionStrong
        color: Theme.accentText
    }
}
