import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

CoverBackground {
    Column {
        anchors.centerIn: parent
        width: parent.width - 2*Theme.paddingLarge
        spacing: Theme.paddingMedium

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            color: Theme.highlightColor
            text: "Fernablage"
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeSmall
            wrapMode: Text.WordWrap
            text: !Rclone.daemonRunning ? qsTr("Dienst aus")
                : Rclone.mountedCount === 0 ? qsTr("Nichts eingebunden")
                : qsTr("%1 eingebunden").arg(Rclone.mountedCount)
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            visible: Rclone.pendingUploads > 0
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.secondaryHighlightColor
            text: qsTr("%1 Uploads laufen").arg(Rclone.pendingUploads)
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            visible: Rclone.failedUploads > 0
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.errorColor
            text: qsTr("%1 Uploads fehlgeschlagen").arg(Rclone.failedUploads)
        }
    }
}
