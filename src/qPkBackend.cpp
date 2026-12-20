/*******************************************************************************
 * Copyright (C) 2008-2013 Konstantinos Smanis <konstantinos.smanis@gmail.com> *
 *                                                                             *
 * This program is free software: you can redistribute it and/or modify it     *
 * under the terms of the GNU General Public License as published by the Free  *
 * Software Foundation, either version 3 of the License, or (at your option)   *
 * any later version.                                                          *
 *                                                                             *
 * This program is distributed in the hope that it will be useful, but WITHOUT *
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or       *
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for    *
 * more details.                                                               *
 *                                                                             *
 * You should have received a copy of the GNU General Public License along     *
 * with this program. If not, see <http://www.gnu.org/licenses/>.              *
 *******************************************************************************/

//Own
#include "qPkBackend.h"

//Qt
#include <QEventLoop>
#include <QTimer>
#include <QFile>
#include <QRegularExpression>
#include <sys/stat.h>
#include <QSet>

//KDE
#include <KLocalizedString>

//PackageKit
#include <PackageKit/Daemon>

//Taken from KDE playground/sysadmin/apper "as is"
static QString statusToString(PackageKit::Transaction::Status status)
{
    switch (status) {
    case PackageKit::Transaction::StatusSetup:
        return i18nc("transaction state, the daemon is in the process of starting",
                     "Waiting for service to start");
    case PackageKit::Transaction::StatusWait:
        return i18nc("transaction state, the transaction is waiting for another to complete",
                     "Waiting for other tasks");
    case PackageKit::Transaction::StatusRunning:
        return i18nc("transaction state, just started",
                     "Running task");
    case PackageKit::Transaction::StatusQuery:
        return i18nc("transaction state, is querying data",
                     "Querying");
    case PackageKit::Transaction::StatusInfo:
        return i18nc("transaction state, getting data from a server",
                     "Getting information");
    case PackageKit::Transaction::StatusRemove:
        return i18nc("transaction state, removing packages",
                     "Removing packages");
    case PackageKit::Transaction::StatusDownload:
        return i18nc("transaction state, downloading package files",
                     "Downloading packages");
    case PackageKit::Transaction::StatusInstall:
        return i18nc("transaction state, installing packages",
                     "Installing packages");
    case PackageKit::Transaction::StatusRefreshCache:
        return i18nc("transaction state, refreshing internal lists",
                     "Refreshing software list");
    case PackageKit::Transaction::StatusUpdate:
        return i18nc("transaction state, installing updates",
                     "Updating packages");
    case PackageKit::Transaction::StatusCleanup:
        return i18nc("transaction state, removing old packages, and cleaning config files",
                     "Cleaning up packages");
    case PackageKit::Transaction::StatusObsolete:
        return i18nc("transaction state, obsoleting old packages",
                     "Obsoleting packages");
    case PackageKit::Transaction::StatusDepResolve:
        return i18nc("transaction state, checking the transaction before we do it",
                     "Resolving dependencies");
    case PackageKit::Transaction::StatusSigCheck:
        return i18nc("transaction state, checking if we have all the security keys for the operation",
                     "Checking signatures");
    case PackageKit::Transaction::StatusTestCommit:
        return i18nc("transaction state, when we're doing a test transaction",
                     "Testing changes");
    case PackageKit::Transaction::StatusCommit:
        return i18nc("transaction state, when we're writing to the system package database",
                     "Committing changes");
    case PackageKit::Transaction::StatusRequest:
        return i18nc("transaction state, requesting data from a server",
                     "Requesting data");
    case PackageKit::Transaction::StatusFinished:
        return i18nc("transaction state, all done!",
                     "Finished");
    case PackageKit::Transaction::StatusCancel:
        return i18nc("transaction state, in the process of cancelling",
                     "Cancelling");
    case PackageKit::Transaction::StatusDownloadRepository:
        return i18nc("transaction state, downloading metadata",
                     "Downloading repository information");
    case PackageKit::Transaction::StatusDownloadPackagelist:
        return i18nc("transaction state, downloading metadata",
                     "Downloading list of packages");
    case PackageKit::Transaction::StatusDownloadFilelist:
        return i18nc("transaction state, downloading metadata",
                     "Downloading file lists");
    case PackageKit::Transaction::StatusDownloadChangelog:
        return i18nc("transaction state, downloading metadata",
                     "Downloading lists of changes");
    case PackageKit::Transaction::StatusDownloadGroup:
        return i18nc("transaction state, downloading metadata",
                     "Downloading groups");
    case PackageKit::Transaction::StatusDownloadUpdateinfo:
        return i18nc("transaction state, downloading metadata",
                     "Downloading update information");
    case PackageKit::Transaction::StatusRepackaging:
        return i18nc("transaction state, repackaging delta files",
                     "Repackaging files");
    case PackageKit::Transaction::StatusLoadingCache:
        return i18nc("transaction state, loading databases",
                     "Loading cache");
    case PackageKit::Transaction::StatusScanApplications:
        return i18nc("transaction state, scanning for running processes",
                     "Scanning installed applications");
    case PackageKit::Transaction::StatusGeneratePackageList:
        return i18nc("transaction state, generating a list of packages installed on the system",
                     "Generating package lists");
    case PackageKit::Transaction::StatusWaitingForLock:
        return i18nc("transaction state, when we're waiting for the native tools to exit",
                     "Waiting for package manager lock");
    case PackageKit::Transaction::StatusWaitingForAuth:
        return i18nc("waiting for user to type in a password",
                     "Waiting for authentication");
    case PackageKit::Transaction::StatusScanProcessList:
        return i18nc("we are updating the list of processes",
                     "Updating the list of running applications");
    case PackageKit::Transaction::StatusCheckExecutableFiles:
        return i18nc("we are checking executable files in use",
                     "Checking for applications currently in use");
    case PackageKit::Transaction::StatusCheckLibraries:
        return i18nc("we are checking for libraries in use",
                     "Checking for libraries currently in use");
    case PackageKit::Transaction::StatusCopyFiles:
        return i18nc("we are copying package files to prepare to install",
                     "Copying files");
    case PackageKit::Transaction::StatusRunHook:
		return i18nc("we are running the install hooks", "Running install hooks");
    case PackageKit::Transaction::StatusUnknown:
        return i18nc("we received an unknown status", "Unknown status");
    }
    return QString();
}

QPkBackend::QPkBackend(QObject *parent) : QObject(parent)
{
    m_t = nullptr;
}
QPkBackend::~QPkBackend()
{
}

static QString uniqueInstalledPackage(PackageKit::Transaction *transaction)
{
    if (!transaction) return {};
    QEventLoop loop;
    QSet<QString> ids;
    bool success = false;
    QObject::connect(transaction, &PackageKit::Transaction::package, &loop,
                     [&](PackageKit::Transaction::Info info, const QString &id) {
        if (info == PackageKit::Transaction::InfoInstalled) ids.insert(id);
    });
    QObject::connect(transaction, &PackageKit::Transaction::finished, &loop,
                     [&](PackageKit::Transaction::Exit status) {
        success = status == PackageKit::Transaction::ExitSuccess;
        loop.quit();
    });
    QObject::connect(transaction, &QObject::destroyed, &loop, &QEventLoop::quit);
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return success && ids.size() == 1 ? *ids.cbegin() : QString();
}

QStringList QPkBackend::ownerPackage(const QString &fileName)
{
    using Tx = PackageKit::Transaction;
    auto id = uniqueInstalledPackage(PackageKit::Daemon::searchFiles(fileName, Tx::FilterInstalled));
    // Debian split kernels install a hard link in /boot. Only the original
    // path in /usr/lib/modules is recorded in the package database.
    static const QRegularExpression image(QStringLiteral(R"(^/boot/vmlinuz-([0-9][a-zA-Z0-9._+-]*)\z)"));
    const auto match = image.match(fileName);
    if (id.isEmpty() && match.hasMatch()) {
        const auto release = match.captured(1);
        const auto binary = QStringLiteral("/usr/lib/modules/%1/vmlinuz").arg(release);
        struct stat boot{}, modules{};
        if (::lstat(QFile::encodeName(fileName).constData(), &boot) != 0 || !S_ISREG(boot.st_mode)
            || ::lstat(QFile::encodeName(binary).constData(), &modules) != 0
            || boot.st_dev != modules.st_dev || boot.st_ino != modules.st_ino) return {};
        const auto owner = uniqueInstalledPackage(PackageKit::Daemon::searchFiles(binary, Tx::FilterInstalled));
        const QString binaryName = QStringLiteral("linux-binary-") + release;
        if (owner.isEmpty() || Tx::packageName(owner) != binaryName) return {};
        const QString imageName = QStringLiteral("linux-image-") + release;
        id = uniqueInstalledPackage(PackageKit::Daemon::resolve(imageName, Tx::FilterInstalled));
        if (id.isEmpty() || Tx::packageName(id) != imageName || Tx::packageVersion(owner) != Tx::packageVersion(id)
            || Tx::packageArch(owner) != Tx::packageArch(id)) return {};
        m_owners.insert(binaryName, owner);
        m_splitBinaries.insert(imageName, binaryName);
    }
    if (id.isEmpty()) return {};
    const auto name = PackageKit::Transaction::packageName(id);
    m_owners.insert(name, id);
    return {name, PackageKit::Transaction::packageVersion(id)};
}

void QPkBackend::markForRemoval(const QString &packageName)
{
    if (m_remove.contains(packageName)) return;
    const auto id = uniqueInstalledPackage(PackageKit::Daemon::resolve(packageName, PackageKit::Transaction::FilterInstalled));
    if (id.isEmpty() || PackageKit::Transaction::packageName(id) != packageName
        || (m_owners.contains(packageName) && m_owners.value(packageName) != id)) return;
    if (m_splitBinaries.contains(packageName)) {
        const auto binary = m_splitBinaries.value(packageName);
        markForRemoval(binary);
        if (!m_remove.contains(binary)) return;
    }
    m_remove.append(packageName);
    m_removeIds.append(id);
}

QStringList QPkBackend::markedForRemoval() const
{
    return m_remove;
}
// Some backends can propose removing dependent packages even when
// allowDeps is false. Never approve more than the user saw in the dialog.
static bool removalMatches(const QStringList &ids)
{
    using Tx = PackageKit::Transaction;
    if (ids.isEmpty()) return false;
    auto *preview = PackageKit::Daemon::removePackages(ids, false, false, Tx::TransactionFlagSimulate);
    if (!preview) return false;
    QEventLoop loop;
    QSet<QString> removals;
    bool success = false;
    bool unexpected = false;
    QObject::connect(preview, &Tx::package, &loop, [&](Tx::Info info, const QString &id) {
        if (info == Tx::InfoRemoving) removals.insert(id);
        else if (info == Tx::InfoInstalling || info == Tx::InfoUpdating || info == Tx::InfoObsoleting
                 || info == Tx::InfoDowngrading || info == Tx::InfoReinstalling) unexpected = true;
    });
    QObject::connect(preview, &Tx::finished, &loop, [&](Tx::Exit status) {
        success = status == Tx::ExitSuccess;
        loop.quit();
    });
    QObject::connect(preview, &QObject::destroyed, &loop, &QEventLoop::quit);
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return success && !unexpected && removals == QSet<QString>(ids.begin(), ids.end());
}

void QPkBackend::removePackages()
{
    if (!removalMatches(m_removeIds)) {
        Q_EMIT finished(false);
        return;
    }
    m_t = PackageKit::Daemon::removePackages(m_removeIds, false, false);
    if (!m_t) {
        Q_EMIT finished(false);
        return;
    }
    connect(m_t, &PackageKit::Transaction::percentageChanged, this, &QPkBackend::slotUpdateProgress);
    connect(m_t, &PackageKit::Transaction::statusChanged, this, &QPkBackend::slotUpdateProgress);
    connect(m_t, &PackageKit::Transaction::finished, this, [this](PackageKit::Transaction::Exit status) {
        m_t = nullptr;
        Q_EMIT finished(status == PackageKit::Transaction::ExitSuccess);
    });
    connect(m_t, &QObject::destroyed, this, [this] {
        if (m_t) {
            m_t = nullptr;
            Q_EMIT finished(false);
        }
    });
}
void QPkBackend::undoChanges()
{
    m_remove.clear();
    m_removeIds.clear();
}

void QPkBackend::slotUpdateProgress()
{
    if (m_t) Q_EMIT progress(statusToString(m_t->status()), m_t->percentage());
}
