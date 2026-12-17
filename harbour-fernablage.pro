TARGET = harbour-fernablage

CONFIG += sailfishapp c++11
# gui-private for QZipReader (unpacks the rclone download)
QT += quick network gui-private dbus

QMAKE_LFLAGS += -rdynamic

# Sailfish Secrets: plain LIBS (PKGCONFIG would disturb sailfishapp)
LIBS += -lsailfishsecrets
INCLUDEPATH += /usr/include/Sailfish

SOURCES += src/harbour-fernablage.cpp \
    src/rcclient.cpp \
    src/rclonemanager.cpp \
    src/rcloneinstaller.cpp \
    src/secretstore.cpp

HEADERS += src/rcclient.h \
    src/rclonemanager.h \
    src/rcloneinstaller.h \
    src/paths.h \
    src/secretstore.h

DISTFILES += qml/harbour-fernablage.qml \
    qml/cover/CoverPage.qml \
    qml/pages/*.qml \
    rpm/harbour-fernablage.spec \
    harbour-fernablage.desktop \
    systemd/harbour-fernablage-rclone.service \
    systemd/harbour-fernablage-automount.service

SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172
