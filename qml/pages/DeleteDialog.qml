import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

// explicit confirmation: a remorse timer got lost when the list or page
// changed during its countdown (0.1.3)
Dialog {
    id: dialog
    property string name

    onAccepted: Rclone.deleteRemote(name)

    Column {
        width: parent.width
        spacing: Theme.paddingLarge

        DialogHeader {
            title: "„" + dialog.name + "“ löschen?"
            acceptText: "Löschen"
        }

        Label {
            x: Theme.horizontalPageMargin
            width: parent.width - 2*x
            wrapMode: Text.WordWrap
            color: Theme.highlightColor
            text: "Die Verbindung und ihre Zugangsdaten werden aus Fernablage entfernt. "
                  + "Die Dateien auf dem Server bleiben unberührt."
        }
    }
}
