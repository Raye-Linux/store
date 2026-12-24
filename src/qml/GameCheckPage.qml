// SPDX-License-Identifier: GPL-3.0-or-later
// "Does this game work?": a person types or picks a game and reads one
// plain answer, where it comes from and the day it was checked.
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import org.raye.store
import org.raye.store.data

PageScroll {
    id: page
    maxWidth: 820

    property string asked: ""
    readonly property var result: checker.revision >= 0 && asked !== "" ? checker.answer(asked) : null

    function ask(name) {
        field.text = name
        asked = name
    }

    GameChecker { id: checker }

    // a name can be typed as soon as the page opens
    Component.onCompleted: Qt.callLater(field.forceActiveFocus)

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.s2
        Text {
            Layout.fillWidth: true
            text: i18nc("@title page", "Does this game work?")
            font: Theme.title
            color: Theme.text
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            text: i18n("Type the name of a game, then press Enter.")
            font: Theme.body
            color: Theme.textSecondary
            wrapMode: Text.Wrap
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: -Theme.s4
        spacing: Theme.s3
        QQC2.TextField {
            id: field
            Layout.fillWidth: true
            font: Theme.body
            placeholderText: i18nc("@info:placeholder", "Name of a game")
            Accessible.name: placeholderText
            maximumLength: 100
            onAccepted: page.asked = text.trim()
        }
        Flow {
            Layout.fillWidth: true
            spacing: Theme.s3
            visible: field.text.trim() !== page.asked
            Repeater {
                model: field.text.trim() !== page.asked ? checker.suggest(field.text) : []
                delegate: Chip {
                    required property string modelData
                    text: modelData
                    onClicked: page.ask(modelData)
                }
            }
        }
    }

    // the answer
    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: -Theme.s4
        implicitHeight: card.implicitHeight + 2 * Theme.s6
        visible: page.result !== null
        radius: Theme.radiusCard
        color: Theme.control
        border.width: 1
        border.color: Theme.strokeSurface

        ColumnLayout {
            id: card
            anchors.fill: parent
            anchors.margins: Theme.s6
            spacing: Theme.s3
            Text {
                Layout.fillWidth: true
                text: page.result ? page.result.title : ""
                textFormat: Text.PlainText
                font: Theme.bodyStrong
                color: Theme.textSecondary
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                text: page.result ? page.result.headline : ""
                textFormat: Text.PlainText
                font: Theme.subtitle
                color: !page.result ? Theme.text
                     : page.result.verdict === "works" ? Theme.success
                     : page.result.verdict === "change" ? Theme.caution
                     : page.result.verdict === "blocked" ? Theme.critical : Theme.text
                wrapMode: Text.Wrap
                Accessible.role: Accessible.Heading
                Accessible.name: text
            }
            Text {
                Layout.fillWidth: true
                text: page.result ? page.result.detail : ""
                textFormat: Text.PlainText
                font: Theme.body
                color: Theme.text
                wrapMode: Text.Wrap
            }
            // selectable: a launch option is copied from here
            TextEdit {
                Layout.fillWidth: true
                visible: text !== ""
                text: page.result ? page.result.change : ""
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                font: Theme.body
                color: Theme.text
                selectionColor: Theme.accent
                selectedTextColor: Theme.textOnAccent
                wrapMode: TextEdit.Wrap
                Accessible.name: text
            }
            Repeater {
                model: page.result ? page.result.sources : []
                delegate: Text {
                    required property var modelData
                    Layout.fillWidth: true
                    text: modelData.licence !== ""
                          ? i18nc("@info source of an answer, its license, a date", "Source: %1 (%2). Checked on %3.", modelData.name, modelData.licence, modelData.checked)
                          : i18nc("@info source of an answer, a date", "Source: %1. Checked on %2.", modelData.name, modelData.checked)
                    textFormat: Text.PlainText
                    font: Theme.caption
                    color: Theme.textSecondary
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.s3
        visible: installedGames.count > 0
        SectionHeader {
            Layout.fillWidth: true
            title: i18nc("@title", "Installed from Steam on this PC")
            showAll: false
        }
        Flow {
            Layout.fillWidth: true
            spacing: Theme.s3
            Repeater {
                id: installedGames
                model: checker.installed
                delegate: Chip {
                    required property string modelData
                    text: modelData
                    onClicked: page.ask(modelData)
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        text: i18n("This is what players reported and what anti-cheat makers allow. An update of a game can change it at any time. Data: ProtonDB (ODbL) and Are We Anti-Cheat Yet (MIT).")
        font: Theme.caption
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }
}
