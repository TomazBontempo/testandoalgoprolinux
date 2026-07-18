/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rclonemountworker.h"
#include "rclonemount_debug.h"

#include <KConfig>
#include <KConfigGroup>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTextStream>

#include <sys/stat.h>

RcloneMountWorker::RcloneMountWorker(const QByteArray &protocol, const QByteArray &poolSocket, const QByteArray &appSocket)
    : KIO::ForwardingWorkerBase(protocol, poolSocket, appSocket)
{
    KConfig config(QStringLiteral("kio_rclonemountrc"));
    const KConfigGroup general = config.group(QStringLiteral("General"));

    m_mountRoot = QDir::cleanPath(general.readEntry(QStringLiteral("MountRoot"), QStringLiteral("/mnt/cloud")));
    m_configuredRemotes = general.readEntry(QStringLiteral("Remotes"), QStringList());

    // Segurança em primeiro lugar: sem configuração explícita, o worker
    // permanece em modo de diagnóstico e nunca encaminha nada para
    // /mnt/cloud. Defina DiagnosticMode=false após validar o log.
    m_diagnosticMode = general.readEntry(QStringLiteral("DiagnosticMode"), true);
    if (qEnvironmentVariableIsSet("KIO_RCLONEMOUNT_DIAGNOSTIC")) {
        m_diagnosticMode = qEnvironmentVariableIntValue("KIO_RCLONEMOUNT_DIAGNOSTIC") != 0;
    }

    qCInfo(RCLONEMOUNT_LOG) << "Worker iniciado. MountRoot:" << m_mountRoot
                            << "Remotes:" << (m_configuredRemotes.isEmpty() ? QStringLiteral("(auto)") : m_configuredRemotes.join(QLatin1Char(',')))
                            << "DiagnosticMode:" << m_diagnosticMode;
}

RcloneMountWorker::~RcloneMountWorker() = default;

QStringList RcloneMountWorker::remoteNames() const
{
    if (!m_configuredRemotes.isEmpty()) {
        return m_configuredRemotes;
    }
    // Ler o conteúdo do diretório-pai (/mnt/cloud) enumera os pontos de
    // montagem sem atravessá-los, portanto não aciona os automounts.
    return QDir(m_mountRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}

bool RcloneMountWorker::isKnownRemote(const QString &name) const
{
    return remoteNames().contains(name);
}

QStringList RcloneMountWorker::pathSegments(const QUrl &url)
{
    return url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
}

bool RcloneMountWorker::hasRelativeComponents(const QStringList &segments)
{
    return segments.contains(QStringLiteral(".")) || segments.contains(QStringLiteral(".."));
}

void RcloneMountWorker::logOperation(const QString &operation, const QUrl &url, const QUrl &secondUrl)
{
    QString line = QStringLiteral("%1  %2  %3")
                       .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), operation, url.toDisplayString());
    if (!secondUrl.isEmpty()) {
        line += QStringLiteral(" -> ") + secondUrl.toDisplayString();
    }

    qCInfo(RCLONEMOUNT_LOG).noquote() << line;

    if (!m_diagnosticMode) {
        return;
    }

    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/kio_rclonemount");
    QDir().mkpath(dir);
    QFile logFile(dir + QLatin1String("/diagnostic.log"));
    if (logFile.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream stream(&logFile);
        stream << line << QLatin1Char('\n');
    }
}

KIO::UDSEntry RcloneMountWorker::makeDirEntry(const QString &name) const
{
    KIO::UDSEntry entry;
    entry.reserve(6);
    entry.fastInsert(KIO::UDSEntry::UDS_NAME, name);
    entry.fastInsert(KIO::UDSEntry::UDS_FILE_TYPE, S_IFDIR);
    entry.fastInsert(KIO::UDSEntry::UDS_ACCESS, 0700);
    entry.fastInsert(KIO::UDSEntry::UDS_MIME_TYPE, QStringLiteral("inode/directory"));
    entry.fastInsert(KIO::UDSEntry::UDS_ICON_NAME, QStringLiteral("folder-remote"));
    entry.fastInsert(KIO::UDSEntry::UDS_MODIFICATION_TIME, QDateTime::currentSecsSinceEpoch());
    return entry;
}

KIO::UDSEntry RcloneMountWorker::makeDiagnosticPlaceholderEntry() const
{
    KIO::UDSEntry entry;
    entry.reserve(6);
    entry.fastInsert(KIO::UDSEntry::UDS_NAME, QStringLiteral("MODO-DIAGNOSTICO.txt"));
    entry.fastInsert(KIO::UDSEntry::UDS_DISPLAY_NAME, QStringLiteral("Modo diagnóstico ativo — veja ~/.cache/kio_rclonemount/diagnostic.log"));
    entry.fastInsert(KIO::UDSEntry::UDS_FILE_TYPE, S_IFREG);
    entry.fastInsert(KIO::UDSEntry::UDS_SIZE, 0);
    entry.fastInsert(KIO::UDSEntry::UDS_ACCESS, 0400);
    entry.fastInsert(KIO::UDSEntry::UDS_MIME_TYPE, QStringLiteral("text/plain"));
    return entry;
}

KIO::WorkerResult RcloneMountWorker::diagnosticRefusal()
{
    return KIO::WorkerResult::fail(
        KIO::ERR_UNSUPPORTED_ACTION,
        QStringLiteral("kio_rclonemount está em modo de diagnóstico: nenhuma operação toca /mnt/cloud e nada é montado. "
                       "A operação foi registrada em ~/.cache/kio_rclonemount/diagnostic.log. "
                       "Defina DiagnosticMode=false em ~/.config/kio_rclonemountrc para ativar o modo normal."));
}

KIO::WorkerResult RcloneMountWorker::stat(const QUrl &url)
{
    logOperation(QStringLiteral("stat"), url);

    const QStringList segments = pathSegments(url);
    if (hasRelativeComponents(segments)) {
        return KIO::WorkerResult::fail(KIO::ERR_MALFORMED_URL, url.toDisplayString());
    }

    // Raiz do protocolo (rclonemount:/): entrada sintética, sem tocar o disco.
    if (segments.isEmpty()) {
        statEntry(makeDirEntry(QStringLiteral(".")));
        return KIO::WorkerResult::pass();
    }

    // Primeiro nível (rclonemount:/OneDrive): é aqui que o Dolphin consulta os
    // atalhos da visão Network. A resposta é criada em memória, sem consultar
    // /mnt/cloud/<remote>, então os automounts permanecem inativos.
    if (segments.size() == 1) {
        const QString remote = segments.first();
        if (!isKnownRemote(remote)) {
            return KIO::WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString());
        }
        statEntry(makeDirEntry(remote));
        return KIO::WorkerResult::pass();
    }

    if (m_diagnosticMode) {
        statEntry(makeDirEntry(segments.last()));
        return KIO::WorkerResult::pass();
    }

    // Caminhos mais profundos já estão "dentro" do remote: encaminhar para
    // file:///mnt/cloud/... (aciona o automount, que é o comportamento desejado).
    return ForwardingWorkerBase::stat(url);
}

KIO::WorkerResult RcloneMountWorker::listDir(const QUrl &url)
{
    logOperation(QStringLiteral("listDir"), url);

    const QStringList segments = pathSegments(url);
    if (hasRelativeComponents(segments)) {
        return KIO::WorkerResult::fail(KIO::ERR_MALFORMED_URL, url.toDisplayString());
    }

    // Listagem da raiz: um item sintético por remote, sem tocar os mounts.
    if (segments.isEmpty()) {
        listEntry(makeDirEntry(QStringLiteral(".")));
        const QStringList remotes = remoteNames();
        for (const QString &remote : remotes) {
            listEntry(makeDirEntry(remote));
        }
        return KIO::WorkerResult::pass();
    }

    if (!isKnownRemote(segments.first())) {
        return KIO::WorkerResult::fail(KIO::ERR_DOES_NOT_EXIST, url.toDisplayString());
    }

    if (m_diagnosticMode) {
        listEntry(makeDirEntry(QStringLiteral(".")));
        listEntry(makeDiagnosticPlaceholderEntry());
        return KIO::WorkerResult::pass();
    }

    // Entrar no remote: encaminhado para file:///mnt/cloud/<remote>/...,
    // o que dispara somente o automount daquele remote.
    return ForwardingWorkerBase::listDir(url);
}

KIO::WorkerResult RcloneMountWorker::mimetype(const QUrl &url)
{
    logOperation(QStringLiteral("mimetype"), url);

    const QStringList segments = pathSegments(url);
    if (segments.size() <= 1) {
        mimeType(QStringLiteral("inode/directory"));
        return KIO::WorkerResult::pass();
    }
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::mimetype(url);
}

KIO::WorkerResult RcloneMountWorker::get(const QUrl &url)
{
    logOperation(QStringLiteral("get"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::get(url);
}

KIO::WorkerResult RcloneMountWorker::put(const QUrl &url, int permissions, KIO::JobFlags flags)
{
    logOperation(QStringLiteral("put"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::put(url, permissions, flags);
}

KIO::WorkerResult RcloneMountWorker::mkdir(const QUrl &url, int permissions)
{
    logOperation(QStringLiteral("mkdir"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::mkdir(url, permissions);
}

KIO::WorkerResult RcloneMountWorker::rename(const QUrl &src, const QUrl &dest, KIO::JobFlags flags)
{
    logOperation(QStringLiteral("rename"), src, dest);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::rename(src, dest, flags);
}

KIO::WorkerResult RcloneMountWorker::copy(const QUrl &src, const QUrl &dest, int permissions, KIO::JobFlags flags)
{
    logOperation(QStringLiteral("copy"), src, dest);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::copy(src, dest, permissions, flags);
}

KIO::WorkerResult RcloneMountWorker::del(const QUrl &url, bool isfile)
{
    logOperation(QStringLiteral("del"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::del(url, isfile);
}

KIO::WorkerResult RcloneMountWorker::symlink(const QString &target, const QUrl &dest, KIO::JobFlags flags)
{
    logOperation(QStringLiteral("symlink"), dest);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::symlink(target, dest, flags);
}

KIO::WorkerResult RcloneMountWorker::chmod(const QUrl &url, int permissions)
{
    logOperation(QStringLiteral("chmod"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::chmod(url, permissions);
}

KIO::WorkerResult RcloneMountWorker::setModificationTime(const QUrl &url, const QDateTime &mtime)
{
    logOperation(QStringLiteral("setModificationTime"), url);
    if (m_diagnosticMode) {
        return diagnosticRefusal();
    }
    return ForwardingWorkerBase::setModificationTime(url, mtime);
}

bool RcloneMountWorker::rewriteUrl(const QUrl &url, QUrl &newUrl)
{
    if (url.scheme() != QLatin1String("rclonemount")) {
        return false;
    }

    // rclonemount:/OneDrive/Documentos -> file:///mnt/cloud/OneDrive/Documentos
    const QString candidate = QDir::cleanPath(m_mountRoot + QLatin1Char('/') + url.path());
    if (candidate != m_mountRoot && !candidate.startsWith(m_mountRoot + QLatin1Char('/'))) {
        return false;
    }

    if (candidate != m_mountRoot) {
        const QString firstSegment = candidate.mid(m_mountRoot.size() + 1).section(QLatin1Char('/'), 0, 0);
        if (!isKnownRemote(firstSegment)) {
            return false;
        }
    }

    newUrl = QUrl::fromLocalFile(candidate);
    return true;
}
