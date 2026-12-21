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

            PageHeader { title: "„" + page.name + "“ trennen?" }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                color: Theme.highlightColor
                text: (page.pending < 0
                       ? "rclone antwortet gerade nicht. Es ist unklar, ob noch Dateien hochgeladen werden. "
                       : "")
                      + (page.pending > 0
                       ? page.pending + (page.pending === 1 ? " Datei ist" : " Dateien sind") + " noch nicht fertig hochgeladen. "
                       : "")
                      + (page.failed > 0
                         ? page.failed + (page.failed === 1 ? " Upload ist" : " Uploads sind") + " fehlgeschlagen; rclone versucht es weiter. "
                         : "")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2*x
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: "Beim sofortigen Trennen gehen die Dateien nicht verloren: sie bleiben im Zwischenspeicher "
                      + "der App und werden beim nächsten Einbinden dieser Verbindung hochgeladen. "
                      + "Bis dahin fehlen sie auf dem Server."
            }

            Button {
                visible: page.pending !== 0
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: "Nach dem Hochladen trennen"
                onClicked: {
                    Rclone.unmountWhenDone(page.name)
                    pageStack.pop()
                }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: "Sofort trennen"
                onClicked: {
                    Rclone.unmount(page.name, true)
                    pageStack.pop()
                }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.buttonWidthLarge
                text: "Eingebunden lassen"
                onClicked: pageStack.pop()
            }
        }

        VerticalScrollDecorator { }
    }
}
