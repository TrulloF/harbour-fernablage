import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

// The same layout in all of our apps (github/CLAUDE.md, "About pages"): icon,
// name and version, what the app does, notes, then license and components.
Page {
    id: page

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            PageHeader { title: qsTr("Über Fernablage") }

            Image {
                anchors.horizontalCenter: parent.horizontalCenter
                source: "/usr/share/icons/hicolor/172x172/apps/harbour-fernablage.png"
                width: Theme.iconSizeExtraLarge
                height: width
            }

            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Fernablage" + " " + appVersion
                font.pixelSize: Theme.fontSizeLarge
                color: Theme.highlightColor
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                color: Theme.highlightColor
                text: qsTr("Bindet Netzwerk- und Cloud-Speicher als normale Ordner ein, damit jede App sie nutzen kann: SFTP, SMB, WebDAV/Nextcloud, FTP/FTPS, OneDrive, Google Drive und Dropbox.")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Die Zugangsdaten sind mit rclones Konfigurationsverschlüsselung geschützt, der Schlüssel liegt nur in Sailfish Secrets.")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryColor
                text: qsTr("Lizenz: MIT\nBenutzt %1 (MIT-Lizenz).").arg(Rclone.version ? "rclone " + Rclone.version : "rclone")
            }
        }

        VerticalScrollDecorator {}
    }
}
