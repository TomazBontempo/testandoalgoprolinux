/*
    SPDX-License-Identifier: GPL-2.0-or-later

    Worker KIO "rclonemount": expõe os pontos de automount do rclone
    (por padrão em /mnt/cloud) como um protocolo virtual do KDE, de forma
    que abrir a visão Network do Dolphin NÃO dispare os automounts do
    systemd. Somente entrar de fato em um remote (listDir/get/...) toca o
    caminho real e aciona o mount correspondente.
*/

#pragma once

#include <KIO/ForwardingWorkerBase>
#include <QUrl>

#include <QStringList>

class RcloneMountWorker : public KIO::ForwardingWorkerBase
{
    Q_OBJECT

public:
    RcloneMountWorker(const QByteArray &protocol, const QByteArray &poolSocket, const QByteArray &appSocket);
    ~RcloneMountWorker() override;

    KIO::WorkerResult stat(const QUrl &url) override;
    KIO::WorkerResult listDir(const QUrl &url) override;
    KIO::WorkerResult mimetype(const QUrl &url) override;
    KIO::WorkerResult get(const QUrl &url) override;
    KIO::WorkerResult put(const QUrl &url, int permissions, KIO::JobFlags flags) override;
    KIO::WorkerResult mkdir(const QUrl &url, int permissions) override;
    KIO::WorkerResult rename(const QUrl &src, const QUrl &dest, KIO::JobFlags flags) override;
    KIO::WorkerResult copy(const QUrl &src, const QUrl &dest, int permissions, KIO::JobFlags flags) override;
    KIO::WorkerResult del(const QUrl &url, bool isfile) override;
    KIO::WorkerResult symlink(const QString &target, const QUrl &dest, KIO::JobFlags flags) override;
    KIO::WorkerResult chmod(const QUrl &url, int permissions) override;
    KIO::WorkerResult setModificationTime(const QUrl &url, const QDateTime &mtime) override;

protected:
    bool rewriteUrl(const QUrl &url, QUrl &newUrl) override;

private:
    QStringList remoteNames() const;
    bool isKnownRemote(const QString &name) const;
    static QStringList pathSegments(const QUrl &url);
    static bool hasRelativeComponents(const QStringList &segments);
    void logOperation(const QString &operation, const QUrl &url, const QUrl &secondUrl = QUrl());
    KIO::UDSEntry makeDirEntry(const QString &name) const;
    KIO::UDSEntry makeDiagnosticPlaceholderEntry() const;
    KIO::WorkerResult diagnosticRefusal();

    QString m_mountRoot;
    QStringList m_configuredRemotes;
    bool m_diagnosticMode = true;
};
