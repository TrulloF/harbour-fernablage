import QtQuick 2.0
import Sailfish.Silica 1.0
import harbour.fernablage 1.0

// shown when "Trennen" finds uploads that are not finished
Page {
    id: page
    property string name
    property int pending
    property int failed

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            PageHeader { title: qsTr("„%1“ trennen?").arg(page.name) }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                color: Theme.highlightColor
                text: (page.pending < 0
                       ? qsTr("rclone antwortet gerade nicht. Es ist unklar, ob noch Dateien hochgeladen werden. ")
                       : "")
                      + (page.pending > 0
                       ? (page.pending === 1 ? qsTr("1 Datei ist noch nicht fertig hochgeladen. ") : qsTr("%1 Dateien sind noch nicht fertig hochgeladen. ").arg(page.pending))
                       : "")
                      + (page.failed > 0
                         ? (page.failed === 1 ? qsTr("1 Upload ist fehlgeschlagen; rclone versucht es weiter. ") : qsTr("%1 Uploads sind fehlgeschlagen; rclone versucht es weiter. ").arg(page.failed))
                         : "")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Beim sofortigen Trennen gehen die Dateien nicht verloren: sie bleiben im Zwischenspeicher der App und werden beim nächsten Einbinden dieser Verbindung hochgeladen. Bis dahin fehlen sie auf dem Server.")
            }

            Label {
                visible: page.pending < 0
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Apps, die auf diesen Ordner warten, werden dabei freigegeben und bekommen einen Fehler. Laufende Kopien brechen ab.")
            }

            Button {
                visible: page.pending !== 0
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: qsTr("Nach dem Hochladen trennen")
                onClicked: {
                    Rclone.unmountWhenDone(page.name)
                    pageStack.pop()
                }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: qsTr("Sofort trennen")
                onClicked: {
                    Rclone.unmount(page.name, true)
                    pageStack.pop()
                }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: qsTr("Eingebunden lassen")
                onClicked: pageStack.pop()
            }
        }

        VerticalScrollDecorator { }
    }
}
