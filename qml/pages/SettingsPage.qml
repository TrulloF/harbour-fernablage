import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

Page {
    id: page

    Component.onCompleted: if (Rclone.installed) Installer.checkLatest()

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: "Über Fernablage"
                onClicked: pageStack.push(Qt.resolvedUrl("AboutPage.qml"))
            }
        }

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader { title: "Einstellungen" }

            SectionHeader { text: "Ordner" }

            TextField {
                id: baseField
                width: parent.width
                label: "Eingebunden wird unter"
                text: Rclone.mountBase
                readOnly: Rclone.mountedCount > 0
                description: Rclone.mountedCount > 0
                             ? "Erst alle Verbindungen trennen, dann ändern"
                             : "Kein Ordner, den der Medienindex durchsucht (also nicht unter Dokumente, Bilder, Musik …)"
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: { Rclone.mountBase = text; focus = false }
                onActiveFocusChanged: if (!activeFocus && text !== Rclone.mountBase) Rclone.mountBase = text
            }

            SectionHeader { text: "rclone" }

            DetailItem {
                label: "Installiert"
                value: Rclone.version || (Rclone.installed ? "?" : "nein")
            }
            DetailItem {
                label: "Aktuell"
                value: Installer.latestVersion || "…"
            }
            DetailItem {
                label: "Zugangsdaten"
                value: Rclone.configState === "encrypted" ? "verschlüsselt"
                     : Rclone.configState === "pending" ? "werden verschlüsselt"
                     : Rclone.configState === "locked" ? "gesperrt"
                     : Rclone.configState === "unavailable" ? "nicht verschlüsselt" : "…"
            }
            DetailItem {
                label: "Beim Start einbinden"
                value: Rclone.autoMountCount === 0 ? "keine Verbindung"
                     : Rclone.autoMountCount === 1 ? "1 Verbindung" : Rclone.autoMountCount + " Verbindungen"
            }
            DetailItem {
                label: "Dienst"
                value: Rclone.daemonRunning ? "läuft" : Rclone.starting ? "startet" : "aus"
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: !Installer.running
                text: !Rclone.installed ? "rclone herunterladen"
                    : Installer.latestVersion !== "" && Installer.latestVersion !== Rclone.version
                      ? "Auf " + Installer.latestVersion + " aktualisieren" : "Neu herunterladen"
                onClicked: Installer.install()
            }
            ProgressBar {
                visible: Installer.running
                width: parent.width
                minimumValue: 0
                maximumValue: 1
                value: Installer.progress
                label: Installer.status
            }
            Label {
                visible: !Installer.running && Installer.status !== ""
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: Installer.status + (Rclone.mountedCount > 0 && Installer.progress === 1
                                          ? ". Die neue Version gilt, sobald alle Verbindungen getrennt sind und die App neu startet." : "")
            }

            SectionHeader { text: "So arbeitet Fernablage" }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: "Ein rclone-Dienst (systemd-Benutzerdienst harbour-fernablage-rclone) hält die Verbindungen. "
                      + "Sie bleiben eingebunden, wenn die App geschlossen wird; ohne Verbindungen beendet sich der Dienst mit der App.\n\n"
                      + "Geschriebene Dateien gehen zuerst in den Zwischenspeicher der App und werden direkt danach hochgeladen. "
                      + "„Trennen“ wartet, bis alles oben ist. Was beim Trennen noch nicht oben war, bleibt im Zwischenspeicher "
                      + "und wird beim nächsten Einbinden hochgeladen.\n\n"
                      + "Die Zugangsdaten in ~/.local/share/io.github.trullof/harbour-fernablage/rclone.conf sind mit rclones Konfigurations-"
                      + "verschlüsselung geschützt. Der Schlüssel liegt nur in Sailfish Secrets und ist nach dem ersten "
                      + "Entsperren des Telefons verfügbar. Geht er verloren (z. B. Telefon zurückgesetzt), "
                      + "müssen die Verbindungen neu angelegt werden."
            }
        }

        VerticalScrollDecorator { }
    }
}
