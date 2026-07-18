/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rclonemountworker.h"

#include <QCoreApplication>

#include <cstdio>

// Incorpora rclonemount.json (na raiz do projeto) como metadados do plugin;
// é assim que o KIO descobre o protocolo, mesmo mecanismo do kio-gdrive.
class KIOPluginForMetaData : public QObject
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.kde.kio.worker.rclonemount" FILE "rclonemount.json")
};

extern "C" int Q_DECL_EXPORT kdemain(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("kio_rclonemount"));

    if (argc != 4) {
        fprintf(stderr, "Usage: kio_rclonemount protocol domain-socket1 domain-socket2\n");
        return -1;
    }

    RcloneMountWorker worker(argv[1], argv[2], argv[3]);
    worker.dispatchLoop();
    return 0;
}

#include "main.moc"
