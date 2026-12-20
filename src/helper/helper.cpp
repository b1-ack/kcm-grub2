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
#include <QJsonDocument>
#include <QLockFile>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QDebug>
#include <QDir>
#include <unistd.h>
#include <QRegularExpression>

//KDE
#include <KLocalizedString>
#include <KProcess>
#include <KAuth/HelperSupport>

//Project
#include "../common.h"
#include "../menu.h"
#include "../assets.h"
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
    if (!file.open(QIODevice::WriteOnly)) return false;
    if ((name == BootMenu::layoutPath(grubConfigPath()) || name == BootMenu::sourcePath(grubConfigPath()))
        && !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)) return false;
    return file.write(data) == data.size() && file.commit();
}

ActionReply Helper::defaults(QVariantMap args)
{
    return apply(args, true);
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

    if (operations.testFlag(LayoutFiles)) {
        QFile policy(BootMenu::layoutPath(grubConfigPath()));
        QFile base(BootMenu::sourcePath(grubConfigPath()));
        if (policy.open(QIODevice::ReadOnly)) reply.addData(QStringLiteral("layout"), policy.readAll());
        if (base.open(QIODevice::ReadOnly)) reply.addData(QStringLiteral("baseMenu"), base.readAll());
    }
    if (operations.testFlag(MenuFile)) {
        QFile file(grubMenuPath());
        bool ok = file.open(QIODevice::ReadOnly);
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
        bool ok = file.open(QIODevice::ReadOnly);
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
        bool ok = file.open(QIODevice::ReadOnly);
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
    return apply(args, false);
}

static bool writeOverride(const QString &path, const QByteArray &data)
{
    if (data.isEmpty()) {
        return !QFile::exists(path) || QFile::remove(path);
    }
    return replaceFile(path, data);
}

ActionReply Helper::apply(const QVariantMap &args, bool restore)
{
    QLockFile lock(grubConfigPath() + QStringLiteral(".kcm.lock"));
    if (!lock.tryLock()) {
        return failure(i18n("Another GRUB update is in progress."));
    }
    QFile file(grubConfigPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return failure(file.errorString());
    }
    const auto original = file.readAll();
    const auto settings = GrubSettings::load(grubConfigPath(), QString::fromUtf8(original));
    if (file.error() != QFile::NoError || original != settings.source.toUtf8() || original.contains('\0')
        || settings.revision != args.value(QStringLiteral("revision")).toByteArray() || !settings.errorPath.isEmpty()) {
        return failure(i18n("GRUB settings changed on disk. Reload before saving."));
    }
    file.close();

    QFile backup(grubConfigPath() + QStringLiteral(".original"));
    QByteArray contents, dropIn;
    const auto document = QJsonDocument::fromJson(args.value(QStringLiteral("changes")).toByteArray());
    const auto changes = document.object();
    QJsonObject fragments;
    if (args.contains(QStringLiteral("fragments"))) {
        const auto edits = QJsonDocument::fromJson(args.value(QStringLiteral("fragments")).toByteArray());
        if (restore || !edits.isObject() || !settings.validFragments(edits.object(), changes))
            return failure(i18n("Invalid GRUB settings."));
        fragments = edits.object();
    }
    const auto renames = QJsonDocument::fromJson(args.value(QStringLiteral("renames")).toByteArray()).object();
    QSet<QString> targets;
    for (auto it = renames.begin(); it != renames.end(); ++it) {
        const auto target = it.value().toString();
        if (!fragments.value(it.key()).isNull() || !fragments.value(target).isString()
            || settings.fragments.contains(target) || targets.contains(target))
            return failure(i18n("Invalid GRUB settings."));
        targets.insert(target);
    }
    if (restore) {
        if (!backup.open(QIODevice::ReadOnly)) {
            return failure(i18n("Cannot read the original GRUB configuration."));
        }
        contents = backup.readAll();
        if (contents.isEmpty() || backup.error() != QFile::NoError) {
            return failure(i18n("Cannot read the original GRUB configuration."));
        }
    } else {
        if (!document.isObject() || !settings.render(changes, contents, dropIn)) {
            return failure(i18n("Invalid GRUB settings."));
        }
        if (fragments.isEmpty() && !backup.exists() && !file.copy(backup.fileName())) {
            return failure(file.errorString());
        }
    }
    const bool changeMain = original != contents;
    const bool changeOverride = settings.overrideData != dropIn;
    QFile previous(grubMenuPath());
    if (!previous.open(QIODevice::ReadOnly)) {
        return failure(previous.errorString());
    }
    const auto previousMenu = previous.readAll();
    if (previous.error() != QFile::NoError) {
        return failure(previous.errorString());
    }
    previous.close();
    const auto policyPath = BootMenu::layoutPath(grubConfigPath());
    const auto basePath = BootMenu::sourcePath(grubConfigPath());
    QFile policyFile(policyPath), baseFile(basePath);
    QByteArray oldPolicy, oldBase;
    if (policyFile.exists()) {
        if (!policyFile.open(QIODevice::ReadOnly) || (baseFile.exists() && !baseFile.open(QIODevice::ReadOnly))) {
            return failure(i18n("Cannot read the saved menu layout."));
        }
        oldPolicy = policyFile.readAll();
        if (baseFile.isOpen()) oldBase = baseFile.readAll();
        if (policyFile.error() != QFile::NoError || baseFile.error() != QFile::NoError)
            return failure(i18n("Cannot read the saved menu layout."));
        policyFile.close();
        baseFile.close();
    }
    const bool changeMenu = args.contains(QStringLiteral("layout")) || (restore && !oldPolicy.isEmpty());
    if ((changeMenu || restore) && (BootMenu::digest(oldPolicy) != args.value(QStringLiteral("layoutRevision")).toByteArray()
        || BootMenu::digest(previousMenu) != args.value(QStringLiteral("menuRevision")).toByteArray())) {
        return failure(i18n("GRUB settings changed on disk. Reload before saving."));
    }
    const auto policy = restore ? QByteArray() : changeMenu ? args.value(QStringLiteral("layout")).toByteArray() : oldPolicy;
    if (!BootMenu::validLayout(policy)) return failure(i18n("Invalid saved layout"));
    const auto savedEntry = args.value(QStringLiteral("rawDefaultEntry")).toString();
    const auto language = args.value(QStringLiteral("LANGUAGE")).toByteArray();
    const auto permissions = QFile::permissions(grubMemtestPath());
    const bool toggle = args.contains(QStringLiteral("memtest"));
    QTemporaryDir staging(QFileInfo(grubMenuPath()).absolutePath() + QStringLiteral("/.kcm-grub2-XXXXXX"));
    if (!staging.isValid()) {
        return failure(staging.errorString());
    }
    QStringList generator{grubMkconfigExePath()};
    // Debian's grub-mkconfig has no command-line option for a defaults directory.
    // Redirect only its defaults reads, leaving /etc/grub.d and the tools intact.
    if (!fragments.isEmpty()) {
        QFile program(grubMkconfigExePath());
        if (!program.open(QIODevice::ReadOnly)) return failure(program.errorString());
        auto script = program.readAll();
        const QByteArray prefix = "${sysconfdir}/default/grub";
        if (program.error() != QFile::NoError || !script.startsWith("#!") || script.contains('\0')
            || !script.contains(QByteArray(prefix + ".d/*.cfg")) || !script.contains(QByteArray(". " + prefix + "\n")))
            return failure(i18n("This version of grub-mkconfig cannot check a temporary configuration. No files were saved."));
        const auto draft = staging.filePath(QStringLiteral("grub"));
        const auto copy = staging.filePath(QStringLiteral("grub-mkconfig"));
        const QDir drafts(draft + QStringLiteral(".d"));
        if (!QDir().mkdir(drafts.path()) || !replaceFile(draft, contents))
            return failure(i18n("Cannot write the GRUB configuration."));
        auto proposed = settings.fragments;
        for (auto it = fragments.begin(); it != fragments.end(); ++it) {
            if (it.value().isNull()) proposed.remove(it.key());
            else proposed.insert(it.key(), it.value());
        }
        const auto managed = QFileInfo(settings.overridePath).fileName();
        if (dropIn.isEmpty()) proposed.remove(managed);
        else proposed.insert(managed, QString::fromUtf8(dropIn));
        for (auto it = proposed.begin(); it != proposed.end(); ++it) {
            const auto path = drafts.filePath(it.key());
            if (!replaceFile(path, it.value().toString().toUtf8()))
                return failure(i18n("Cannot write the GRUB configuration."));
            auto check = executeCommand({QStringLiteral("/bin/sh"), QStringLiteral("-n"), path});
            if (check.failed()) return check;
        }
        script.replace(prefix, quoteWord(draft).toUtf8());
        if (!replaceFile(copy, script)) return failure(i18n("Cannot write the GRUB configuration."));
        generator = {QStringLiteral("/bin/sh"), copy};
    }
    Assets::Transaction assets;
    const auto assetError = assets.apply(QFileInfo(grubMenuPath()).dir().filePath(QStringLiteral("themes")), args.value(QStringLiteral("assets")).toByteArray());
    if (!assetError.isEmpty()) return failure(i18n("Cannot update theme or font: %1", assetError));
    bool mainWritten = fragments.isEmpty() && changeMain;
    if (mainWritten && !replaceFile(grubConfigPath(), contents)) {
        return failure(i18n("Cannot write the GRUB configuration."));
    }
    const QDir directory = QFileInfo(settings.overridePath).dir();
    QStringList written;
    QHash<QString, QFile::Permissions> permissionsBefore;
    bool createdDirectory = false;
    bool policyWritten = false;
    bool overrideWritten = false;
    bool envWritten = false;
    QByteArray oldEnv;
    QFile generated(staging.filePath(QStringLiteral("grub.cfg")));
    const auto rollback = [&](ActionReply error) {
        // Release partial generator output before allocating rollback files.
        generated.close();
        if (staging.isValid()) staging.remove();
        bool restored = true;
        if (policyWritten) restored &= writeOverride(policyPath, oldPolicy);
        if (!oldPolicy.isEmpty() || policyWritten) restored &= writeOverride(basePath, oldBase);
        if (mainWritten) {
            restored &= replaceFile(grubConfigPath(), original);
        }
        if (overrideWritten) {
            restored &= writeOverride(settings.overridePath, settings.overrideData);
        }
        for (const auto &name : written) {
            const auto path = directory.filePath(name);
            if (settings.fragments.contains(name)) {
                restored &= replaceFile(path, settings.fragments.value(name).toString().toUtf8())
                    && QFile::setPermissions(path, permissionsBefore.value(name));
            } else {
                restored &= QFile::remove(path);
            }
        }
        if (createdDirectory) restored &= QDir().rmdir(directory.path());
        if (envWritten) {
            restored &= replaceFile(grubEnvPath(), oldEnv);
        }
        if (toggle) {
            restored &= QFile::setPermissions(grubMemtestPath(), permissions);
        }
        if (!restored) {
            return failure(i18n("Could not restore the previous GRUB settings."));
        }
        return error;
    };
    if (changeMenu) {
        if (!writeOverride(policyPath, policy)) return rollback(failure(i18n("Cannot write the menu layout.")));
        policyWritten = true;
    }
    if (fragments.isEmpty() && changeOverride) {
        if (!writeOverride(settings.overridePath, dropIn)) {
            return rollback(failure(i18n("Cannot write the GRUB configuration.")));
        }
        overrideWritten = true;
    }
    if (toggle) {
        const auto flags = QFile::ExeOwner | QFile::ExeUser | QFile::ExeGroup | QFile::ExeOther;
        const auto updated = args.value(QStringLiteral("memtest")).toBool() ? permissions | flags : permissions & ~flags;
        if (!QFile::setPermissions(grubMemtestPath(), updated)) {
            return rollback(failure(i18n("Cannot change memtest permissions.")));
        }
    }
    const auto output = generated.fileName();
    const auto oldLang = qgetenv("LANG");
    if (!language.isEmpty()) {
        qputenv("LANG", QByteArray(language).append(".UTF-8"));
    }
    generator << QStringLiteral("-o") << output;
    auto result = executeCommand(generator);
    if (oldLang.isNull()) {
        qunsetenv("LANG");
    } else {
        qputenv("LANG", oldLang);
    }
    if (result.failed()) {
        if (!fragments.isEmpty()) {
            result.setErrorDescription(i18n("GRUB generation failed. Pending files: %1", fragments.keys().join(QStringLiteral(", ")))
                                       + QLatin1Char('\n') + result.errorDescription());
        }
        return rollback(result);
    }
    const auto checker = grubTool(QStringLiteral("script-check"));
    auto syntax = executeCommand({checker, output});
    if (syntax.failed()) {
        return rollback(syntax);
    }
    if (!generated.open(QIODevice::ReadOnly) || !generated.size()) {
        return rollback(failure(i18n("Cannot read the generated GRUB menu.")));
    }
    const auto menu = generated.readAll();
    if (generated.error() != QFile::NoError || menu.contains('\0') || !menu.isValidUtf8())
        return rollback(failure(i18n("Cannot read the generated GRUB menu.")));
    generated.close();
    staging.remove();
    if (!policy.isEmpty() && !menu.contains(QByteArray("# kcm-grub2-layout ").append(BootMenu::digest(policy)))) {
        return rollback(failure(i18n("The generator did not apply the menu layout. The previous menu was kept.")));
    }
    const auto text = QString::fromUtf8(menu);
    const QRegularExpression entry(QStringLiteral("^[ \\t]*menuentry\\s+"), QRegularExpression::MultilineOption);
    const QRegularExpression kernel(QStringLiteral("^[ \\t]*linux(?:efi|16)?\\s+"), QRegularExpression::MultilineOption);
    if (!text.contains(entry) || (QString::fromUtf8(previousMenu).contains(kernel) && !text.contains(kernel))) {
        return rollback(failure(i18n("The generated menu lost its boot entries or Linux kernels. The previous menu was kept.")));
    }
    const auto font = changes.value(QStringLiteral("GRUB_FONT")).toString();
    if (!font.isEmpty() && (!QFileInfo(font).isFile() || !text.contains(QStringLiteral("loadfont "))
        || !text.contains(QFileInfo(font).fileName()))) {
        return rollback(failure(i18n("Invalid GRUB font")));
    }
    const auto theme = changes.value(QStringLiteral("GRUB_THEME")).toString();
    const QRegularExpression themeLine(QStringLiteral("^[ \\t]*set theme=(.+)$"), QRegularExpression::MultilineOption);
    auto generatedTheme = unquoteWord(themeLine.match(text).captured(1).trimmed());
    if (generatedTheme.startsWith(QLatin1Char('('))) generatedTheme = generatedTheme.section(QLatin1Char(')'), 1);
    if (!theme.isEmpty() && (!QFileInfo(theme).isFile() || !generatedTheme.startsWith(QLatin1Char('/'))
        || !QFileInfo(theme).canonicalFilePath().endsWith(generatedTheme))) {
        return rollback(failure(i18n("GRUB did not load the selected theme. Check the file and gfxterm output.")));
    }
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        if (it.value().isNull()) {
            continue;
        }
        const auto key = it.key();
        if (key == QLatin1String("GRUB_TIMEOUT") || key == QLatin1String("GRUB_TIMEOUT_STYLE")) {
            const auto variable = key.mid(5).toLower();
            const QRegularExpression setting(QStringLiteral("^[ \\t]*set %1=%2[ \\t]*$").arg(variable, QRegularExpression::escape(it.value().toString())),
                                              QRegularExpression::MultilineOption);
            if (!text.contains(setting)) {
                return rollback(failure(i18n("The generated menu does not contain the requested value of %1.", key)));
            }
        }
    }
    const auto requested = savedEntry.isEmpty() ? changes.value(QStringLiteral("GRUB_DEFAULT")).toString() : savedEntry;
    if (!requested.isEmpty() && requested!=QStringLiteral("saved") && !BootMenu::hasEntry(BootMenu::parse(text).items,requested)) {
        return rollback(failure(i18n("The selected entry is missing from the new menu.")));
    }
    if (!previous.open(QIODevice::ReadOnly) || previous.readAll() != previousMenu || previous.error() != QFile::NoError) {
        return rollback(failure(i18n("GRUB settings changed on disk. Reload before saving.")));
    }
    previous.close();
    QSaveFile destination(grubMenuPath());
    if (!destination.open(QIODevice::WriteOnly)
        || destination.write(menu) != menu.size()) {
        return rollback(failure(i18n("Cannot write the GRUB menu.")));
    }
    const auto next = args.value(QStringLiteral("nextEntry")).toString();
    const bool updateNext = args.contains(QStringLiteral("nextEntry"));
    if (!savedEntry.isEmpty() || updateNext) {
        QFile env(grubEnvPath());
        if (!env.open(QIODevice::ReadOnly)) {
            return rollback(failure(env.errorString()));
        }
        oldEnv = env.readAll();
        if (oldEnv.isEmpty() || env.error() != QFile::NoError || savedEntry.startsWith(QLatin1Char('-'))
            || savedEntry.contains(QLatin1Char('\n')) || savedEntry.contains(QChar::Null)) {
            return rollback(failure(i18n("Invalid GRUB settings.")));
        }
        env.close();
        const auto edit = grubTool(QStringLiteral("editenv"));
        if (updateNext) {
            const auto previousNext = args.value(QStringLiteral("previousNext")).toString();
            const auto actual = QRegularExpression(QStringLiteral("^next_entry=(.*)$"), QRegularExpression::MultilineOption)
                                    .match(QString::fromUtf8(oldEnv)).captured(1);
            if (previousNext != actual || next.contains(QLatin1Char('\n')) || next.contains(QChar::Null)) {
                return rollback(failure(i18n("GRUB settings changed on disk. Reload before saving.")));
            }
            if (!next.isEmpty() && next != actual) {
                const auto probe = executeCommand({grubProbeExePath(), QStringLiteral("--target=abstraction"), grubEnvPath()});
                const auto devices = probe.data().value(QStringLiteral("output")).toByteArray();
                // GRUB must be able to clear next_entry at boot. A successful
                // userspace grub-editenv write alone does not establish this.
                const auto fsProbe = executeCommand({grubProbeExePath(), QStringLiteral("--target=fs"), grubEnvPath()});
                const auto fs = fsProbe.data().value(QStringLiteral("output")).toByteArray().trimmed();
                const QRegularExpression clearNext(QStringLiteral(R"(^[ \t]*save_env[ \t]+next_entry(?:[ \t;]|$))"),
                                                   QRegularExpression::MultilineOption);
                if (probe.failed() || !devices.trimmed().isEmpty() || fsProbe.failed() || fs.isEmpty()
                    || fs == "btrfs" || fs == "zfs" || !text.contains(clearNext)) {
                    return rollback(failure(i18n("GRUB may not be able to clear the next boot entry on this device.")));
                }
                if (!BootMenu::hasEntry(BootMenu::parse(text).items,next)) {
                    return rollback(failure(i18n("The selected entry is missing from the new menu.")));
                }
            }
        }
        envWritten = true;
        if (!savedEntry.isEmpty()) {
            auto entryResult = executeCommand({grubSetDefaultExePath(), savedEntry});
            if (entryResult.failed()) {
                return rollback(entryResult);
            }
        }
        if (updateNext) {
            auto nextResult = next.isEmpty()
                ? executeCommand({edit, grubEnvPath(), QStringLiteral("unset"), QStringLiteral("next_entry")})
                : executeCommand({edit, grubEnvPath(), QStringLiteral("set"), QStringLiteral("next_entry=") + next});
            if (nextResult.failed()) {
                return rollback(nextResult);
            }
        }
    }
    if (!fragments.isEmpty()) {
        const auto failed = [&] { return rollback(failure(i18n("Cannot write the GRUB configuration."))); };
        QFile current(grubConfigPath());
        if (!current.open(QIODevice::ReadOnly) || current.readAll() != original || current.error() != QFile::NoError
            || GrubSettings::load(grubConfigPath(), settings.source).revision != settings.revision)
            return rollback(failure(i18n("GRUB settings changed on disk. Reload before saving.")));
        if (!backup.exists() && !file.copy(backup.fileName())) return failed();
        if (changeMain) {
            if (!replaceFile(grubConfigPath(), contents)) return failed();
            mainWritten = true;
        }
        if (QFileInfo(directory.path()).isSymLink()) return failed();
        if (!directory.exists()) {
            if (!QDir().mkdir(directory.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther)) return failed();
            createdDirectory = true;
        }
        const QFileInfo parent(directory.path());
        if (!parent.isDir() || parent.ownerId() != geteuid() || (parent.permissions() & (QFile::WriteGroup | QFile::WriteOther)))
            return failed();
        for (auto it = fragments.begin(); it != fragments.end(); ++it) {
            const auto name = it.key();
            const auto path = directory.filePath(name);
            const QFileInfo info(path);
            if (info.isSymLink() || info.exists() != settings.fragments.contains(name)) return failed();
            if (info.exists()) {
                if (!info.isFile() || info.ownerId() != geteuid() || (info.permissions() & (QFile::WriteGroup | QFile::WriteOther))) return failed();
                permissionsBefore.insert(name, info.permissions());
            }
        }
        for (auto it = renames.begin(); it != renames.end(); ++it) {
            const auto target = it.value().toString();
            const auto path = directory.filePath(target);
            if (!QFile::rename(directory.filePath(it.key()), path)) return failed();
            written << target << it.key();
            if (settings.fragments.value(it.key()) != fragments.value(target)
                && !replaceFile(path, fragments.value(target).toString().toUtf8())) return failed();
        }
        for (auto it = fragments.begin(); it != fragments.end(); ++it) {
            const auto name = it.key();
            if (targets.contains(name) || renames.contains(name)) continue;
            const auto path = directory.filePath(name);
            if (it.value().isNull() ? !QFile::remove(path) : !replaceFile(path, it.value().toString().toUtf8()))
                return failed();
            written.append(name);
        }
        if (changeOverride) {
            if (!writeOverride(settings.overridePath, dropIn)) return failed();
            overrideWritten = true;
        }
    }
    if (!destination.commit()) {
        return rollback(failure(i18n("Cannot write the GRUB menu.")));
    }
    assets.commit();
    if (changeMenu && policy.isEmpty()) QFile::remove(basePath);
    return result;
}

QString Helper::errorDescription(int errorCode, const QString &errorMessage) const
{
    return i18nc("@info", "Error code: <numid>%1</numid><nl/>Error message: <message>%2</message>", errorCode, errorMessage);
}
KAUTH_HELPER_MAIN("org.kde.kcontrol.kcmgrub2", Helper)
