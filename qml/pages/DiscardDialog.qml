import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

// drops uploads that never get through; shows every file that will be lost
Dialog {
    id: dialog
    property string name
    property var files: []

    onAccepted: Rclone.discardPending(name, files)

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            DialogHeader {
                title: "Nicht hochgeladene Dateien verwerfen?"
                acceptText: "Verwerfen"
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                color: Theme.highlightColor
                text: "Diese Fassungen gibt es nur auf dem Telefon. Sie werden endgültig gelöscht; "
                      + "Dateien auf dem Server bleiben unberührt."
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontSizeSmall
                text: dialog.files.join("\n")
            }
        }
        VerticalScrollDecorator { }
    }
}
