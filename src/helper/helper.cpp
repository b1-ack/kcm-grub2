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

//Krazy
//krazy:excludeall=cpp

//Own
#include "helper.h"

//Qt
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QDebug>
#include <QDir>
#include <QRegularExpression>

//KDE
#include <KLocalizedString>
#include <KProcess>
#include <KAuth/HelperSupport>

//Project
#include "../common.h"
#include "../config.h"
#if HAVE_HD
#undef slots
#include <hd.h>
#endif

//The $PATH environment variable is emptied by D-Bus activation,
//so let's provide a sane default. Needed for os-prober to work.
static const QLatin1String path("/usr/sbin:/usr/bin:/sbin:/bin");

Helper::Helper()
{
    qputenv("PATH", path.latin1());
}

ActionReply Helper::executeCommand(const QStringList &command)
{
    KProcess process;
    process.setProgram(command);
    process.setOutputChannelMode(KProcess::MergedChannels);

    qDebug() << "Executing" << command.join(QLatin1String(" "));
    int exitCode = process.execute();
    const QByteArray output = process.readAll();

    ActionReply reply;
    if (exitCode != 0) {
        reply = ActionReply::HelperErrorReply(exitCode);
        QString errorMessage;
        switch (exitCode) {
        case -2:
            errorMessage = i18nc("@info", "The process could not be started.");
            break;
        case -1:
            errorMessage = i18nc("@info", "The process crashed.");
            break;
        default:
            errorMessage = QString::fromUtf8(output);
            break;
        }
        reply.setErrorDescription(i18nc("@info", "Command: <command>%1</command><nl/>", command.join(QLatin1String(" "))) +
                                  errorDescription(exitCode, errorMessage));
    } else {
        reply.addData(QStringLiteral("command"), command);
        reply.addData(QStringLiteral("output"), output);
    }
    return reply;
}
static ActionReply failure(const QString &message)
{
    auto reply = ActionReply::HelperErrorReply();
    reply.setErrorDescription(message);
    return reply;
}

static bool replaceFile(const QString &name, const QByteArray &data)
{
    QSaveFile file(name);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

ActionReply Helper::defaults(QVariantMap)
{
    QFile backup(grubConfigPath() + QStringLiteral(".original"));
    QFile current(grubConfigPath());
    if (!backup.open(QIODevice::ReadOnly) || !current.open(QIODevice::ReadOnly)) {
        return failure(i18n("Cannot read the original GRUB configuration."));
    }
    const auto data = backup.readAll();
    if (data.isEmpty() || backup.error() != QFile::NoError) {
        return failure(i18n("Cannot read the original GRUB configuration."));
    }
    return save({{QStringLiteral("original"), current.readAll()}, {QStringLiteral("rawConfigFileContents"), data}});
}

ActionReply Helper::install(QVariantMap args)
{
    const QString partition = args.value(QStringLiteral("partition")).toString();
    const QString mountPoint = args.value(QStringLiteral("mountPoint")).toString();
    const bool efi = QDir(QStringLiteral("/sys/firmware/efi")).exists();
    const auto device = QFileInfo(partition).canonicalFilePath();
    if (!device.startsWith(QStringLiteral("/dev/")) || QFileInfo(device).path() != QLatin1String("/dev")) {
        return failure(i18n("Invalid boot device."));
    }

    QStringList command{grubInstallExePath()};
    if (efi) {
        const QStorageInfo esp(QStringLiteral("/boot/efi"));
        if (esp.rootPath() != QLatin1String("/boot/efi") || esp.fileSystemType() != "vfat"
            || QFileInfo(QFile::decodeName(esp.device())).canonicalFilePath() != device) {
            return failure(i18n("Select the EFI system partition mounted at /boot/efi."));
        }
        return executeCommand(command << QStringLiteral("--efi-directory=/boot/efi") << QStringLiteral("--boot-directory=/boot"));
    }

    const QString sysPath = QStringLiteral("/sys/class/block/") + QFileInfo(device).fileName();
    if (!QFile::exists(sysPath + QStringLiteral("/partition"))) {
        return failure(i18n("Invalid boot device."));
    }
    QString root = mountPoint;
    if (root.isEmpty()) {
        QTemporaryDir temporary;
        // Never recursively delete a mounted filesystem.
        temporary.setAutoRemove(false);
        if (!temporary.isValid()) {
            return failure(temporary.errorString());
        }
        root = temporary.path();
        auto mounted = executeCommand({QStringLiteral("mount"), device, root});
        if (mounted.failed()) {
            QDir().rmdir(root);
            return mounted;
        }
    } else {
        const QStorageInfo storage(root);
        if (storage.rootPath() != root || QFileInfo(QFile::decodeName(storage.device())).canonicalFilePath() != device) {
            return failure(i18n("Invalid boot device."));
        }
    }
    const auto boot = root == QLatin1String("/boot") ? root : QDir(root).filePath(QStringLiteral("boot"));
    command << QStringLiteral("--boot-directory") << boot;
    if (args.value(QStringLiteral("mbrInstall")).toBool()) {
        const auto disk = QFileInfo(QFileInfo(sysPath).canonicalFilePath()).dir().dirName();
        command << QStringLiteral("/dev/") + disk;
    } else {
        command << QStringLiteral("--force") << device;
    }
    auto result = executeCommand(command);
    if (mountPoint.isEmpty()) {
        auto unmounted = executeCommand({QStringLiteral("umount"), root});
        if (unmounted.failed()) {
            return unmounted;
        }
        QDir().rmdir(root);
    }
    return result;
}
ActionReply Helper::load(QVariantMap args)
{
    ActionReply reply;
    LoadOperations operations = (LoadOperations)(args.value(QStringLiteral("operations")).toInt());

    if (operations.testFlag(MenuFile)) {
        QFile file(grubMenuPath());
        bool ok = file.open(QIODevice::ReadOnly | QIODevice::Text);
        reply.addData(QStringLiteral("menuSuccess"), ok);
        if (ok) {
            reply.addData(QStringLiteral("menuContents"), file.readAll());
        } else {
            reply.addData(QStringLiteral("menuError"), file.error());
            reply.addData(QStringLiteral("menuErrorString"), file.errorString());
        }
    }
    if (operations.testFlag(ConfigurationFile)) {
        QFile file(grubConfigPath());
        bool ok = file.open(QIODevice::ReadOnly | QIODevice::Text);
        reply.addData(QStringLiteral("configSuccess"), ok);
        if (ok) {
            reply.addData(QStringLiteral("configContents"), file.readAll());
        } else {
            reply.addData(QStringLiteral("configError"), file.error());
            reply.addData(QStringLiteral("configErrorString"), file.errorString());
        }
    }
    if (operations.testFlag(EnvironmentFile)) {
        QFile file(grubEnvPath());
        bool ok = file.open(QIODevice::ReadOnly | QIODevice::Text);
        reply.addData(QStringLiteral("envSuccess"), ok);
        if (ok) {
            reply.addData(QStringLiteral("envContents"), file.readAll());
        } else {
            reply.addData(QStringLiteral("envError"), file.error());
            reply.addData(QStringLiteral("envErrorString"), file.errorString());
        }
    }
    if (operations.testFlag(MemtestFile)) {
        bool memtest = QFile::exists(grubMemtestPath());
        reply.addData(QStringLiteral("memtest"), memtest);
        if (memtest) {
            reply.addData(QStringLiteral("memtestOn"), (bool)(QFile::permissions(grubMemtestPath()) & (QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther)));
        }
    }
#if HAVE_HD
    if (operations.testFlag(Vbe)) {
        QStringList gfxmodes;
        hd_data_t hd_data;
        memset(&hd_data, 0, sizeof(hd_data));
        hd_t *hd = hd_list(&hd_data, hw_framebuffer, 1, NULL);
        for (hd_res_t *res = hd ? hd->res : nullptr; res; res = res->next) {
            if (res->any.type == res_framebuffer) {
                gfxmodes += QString(QLatin1String("%1x%2x%3")).arg(QString::number(res->framebuffer.width), QString::number(res->framebuffer.height), QString::number(res->framebuffer.colorbits));
            }
        }
        hd_free_hd_list(hd);
        hd_free_hd_data(&hd_data);
        reply.addData(QLatin1String("gfxmodes"), gfxmodes);
    }
#endif
    if (operations.testFlag(Locales)) {
        reply.addData(QStringLiteral("locales"), QDir(grubLocalePath()).entryList(QStringList() << QStringLiteral("*.mo"), QDir::Files).replaceInStrings(QRegularExpression(QLatin1String("\\.mo$")), QString()));
    }
    return reply;
}
ActionReply Helper::save(QVariantMap args)
{
    QFile file(grubConfigPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return failure(file.errorString());
    }
    const auto original = file.readAll();
    if (file.error() != QFile::NoError || original != args.value(QStringLiteral("original")).toByteArray()) {
        return failure(i18n("GRUB settings changed on disk. Reload before saving."));
    }
    file.close();
    const QString backup = grubConfigPath() + QStringLiteral(".original");
    if (!QFile::exists(backup) && !file.copy(backup)) {
        return failure(file.errorString());
    }

    const auto contents = args.value(QStringLiteral("rawConfigFileContents")).toByteArray();
    const auto savedEntry = args.value(QStringLiteral("rawDefaultEntry")).toString();
    const auto language = args.value(QStringLiteral("LANGUAGE")).toByteArray();
    const auto permissions = QFile::permissions(grubMemtestPath());
    const bool toggle = args.contains(QStringLiteral("memtest"));
    QTemporaryDir staging(QFileInfo(grubMenuPath()).absolutePath() + QStringLiteral("/.kcm-grub2-XXXXXX"));
    if (!staging.isValid()) {
        return failure(staging.errorString());
    }
    if (!replaceFile(grubConfigPath(), contents)) {
        return failure(i18n("Cannot write the GRUB configuration."));
    }
    const auto rollback = [&](ActionReply error) {
        const bool restored = replaceFile(grubConfigPath(), original);
        if ((toggle && !QFile::setPermissions(grubMemtestPath(), permissions)) || !restored) {
            return failure(i18n("Could not restore the previous GRUB settings."));
        }
        return error;
    };
    if (toggle) {
        const auto flags = QFile::ExeOwner | QFile::ExeUser | QFile::ExeGroup | QFile::ExeOther;
        const auto updated = args.value(QStringLiteral("memtest")).toBool() ? permissions | flags : permissions & ~flags;
        if (!QFile::setPermissions(grubMemtestPath(), updated)) {
            return rollback(failure(i18n("Cannot change memtest permissions.")));
        }
    }
    const auto output = staging.filePath(QStringLiteral("grub.cfg"));
    const auto oldLang = qgetenv("LANG");
    if (!language.isEmpty()) {
        qputenv("LANG", QByteArray(language).append(".UTF-8"));
    }
    auto result = executeCommand({grubMkconfigExePath(), QStringLiteral("-o"), output});
    if (oldLang.isNull()) {
        qunsetenv("LANG");
    } else {
        qputenv("LANG", oldLang);
    }
    if (result.failed()) {
        return rollback(result);
    }
    QFile generated(output);
    if (!generated.open(QIODevice::ReadOnly) || !generated.size()) {
        return rollback(failure(i18n("Cannot read the generated GRUB menu.")));
    }
    const auto menu = generated.readAll();
    QSaveFile destination(grubMenuPath());
    if (generated.error() != QFile::NoError || !destination.open(QIODevice::WriteOnly)
        || destination.write(menu) != menu.size()) {
        return rollback(failure(i18n("Cannot write the GRUB menu.")));
    }
    if (!savedEntry.isEmpty()) {
        auto entryResult = executeCommand({grubSetDefaultExePath(), savedEntry});
        if (entryResult.failed()) {
            return rollback(entryResult);
        }
    }
    if (!destination.commit()) {
        return rollback(failure(i18n("Cannot write the GRUB menu.")));
    }
    return result;
}

QString Helper::errorDescription(int errorCode, const QString &errorMessage) const
{
    return i18nc("@info", "Error code: <numid>%1</numid><nl/>Error message: <message>%2</message>", errorCode, errorMessage);
}
KAUTH_HELPER_MAIN("org.kde.kcontrol.kcmgrub2", Helper)
