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
                text: qsTr("Über Fernablage")
                onClicked: pageStack.push(Qt.resolvedUrl("AboutPage.qml"))
            }
        }

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader { title: qsTr("Einstellungen") }

            SectionHeader { text: qsTr("Ordner") }

            TextField {
                id: baseField
                width: parent.width
                label: qsTr("Eingebunden wird unter")
                text: Rclone.mountBase
                readOnly: Rclone.mountedCount > 0
                description: Rclone.mountedCount > 0
                             ? qsTr("Erst alle Verbindungen trennen, dann ändern")
                             : qsTr("Kein Ordner, den der Medienindex durchsucht (also nicht unter Dokumente, Bilder, Musik …)")
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: { Rclone.mountBase = text; focus = false }
                onActiveFocusChanged: if (!activeFocus && text !== Rclone.mountBase) Rclone.mountBase = text
            }

            SectionHeader { text: "rclone" }

            DetailItem {
                label: qsTr("Installiert")
                value: Rclone.version || (Rclone.installed ? "?" : "nein")
            }
            DetailItem {
                label: qsTr("Aktuell")
                value: Installer.latestVersion || "…"
            }
            DetailItem {
                label: qsTr("Zugangsdaten")
                value: Rclone.configState === "encrypted" ? qsTr("verschlüsselt")
                     : Rclone.configState === "pending" ? qsTr("werden verschlüsselt")
                     : Rclone.configState === "locked" ? "gesperrt"
                     : Rclone.configState === "unavailable" ? qsTr("nicht verschlüsselt") : "…"
            }
            DetailItem {
                label: qsTr("Beim Start einbinden")
                value: Rclone.autoMountCount === 0 ? qsTr("keine Verbindung")
                     : Rclone.autoMountCount === 1 ? qsTr("1 Verbindung") : qsTr("%1 Verbindungen").arg(Rclone.autoMountCount)
            }
            DetailItem {
                label: qsTr("Dienst")
                value: Rclone.daemonRunning ? qsTr("läuft") : Rclone.starting ? qsTr("startet") : qsTr("aus")
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: !Installer.running
                text: !Rclone.installed ? qsTr("rclone herunterladen")
                    : Installer.latestVersion !== "" && Installer.latestVersion !== Rclone.version
                      ? qsTr("Auf %1 aktualisieren").arg(Installer.latestVersion) : qsTr("Neu herunterladen")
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
                                          ? qsTr(". Die neue Version gilt, sobald alle Verbindungen getrennt sind und die App neu startet.") : "")
            }

            SectionHeader { text: qsTr("So arbeitet Fernablage") }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Ein rclone-Dienst (systemd-Benutzerdienst harbour-fernablage-rclone) hält die Verbindungen. Sie bleiben eingebunden, wenn die App geschlossen wird; ohne Verbindungen beendet sich der Dienst mit der App.")
                      + "\n\n" + qsTr("Geschriebene Dateien gehen zuerst in den Zwischenspeicher der App und werden direkt danach hochgeladen. „Trennen“ wartet, bis alles oben ist. Was beim Trennen noch nicht oben war, bleibt im Zwischenspeicher und wird beim nächsten Einbinden hochgeladen.")
                      + "\n\n" + qsTr("Die Zugangsdaten in %1 sind mit rclones Konfigurationsverschlüsselung geschützt. Der Schlüssel liegt nur in Sailfish Secrets und ist nach dem ersten Entsperren des Telefons verfügbar. Geht er verloren (z. B. Telefon zurückgesetzt), müssen die Verbindungen neu angelegt werden.").arg("~/.local/share/io.github.trullof/harbour-fernablage/rclone.conf")
            }
        }

        VerticalScrollDecorator { }
    }
}
