// SPDX-License-Identifier: GPL-3.0-or-later
#include "helper.h"
#include "../menu.h"
#include "../config.h"
#include "../common.h"
#include <QJsonDocument>
#include <QMap>
#include <cstdio>
#include <KLocalizedString>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QUuid>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {
ActionReply failed(const QString &message)
{
    auto reply=ActionReply::HelperErrorReply();
    reply.setErrorDescription(message);
    return reply;
}

QString run(const QString &program,const QStringList &args,QByteArray &output,int timeout)
{
    QProcess proc;
    proc.start(program,args);
    if (!proc.waitForStarted() || !proc.waitForFinished(timeout)) {
        proc.kill();
        proc.waitForFinished();
        return program+u" — "_s+proc.errorString();
    }
    if (proc.exitCode()!=0 || proc.exitStatus()!=QProcess::NormalExit)
        return program+u" — "_s+QString::fromLocal8Bit(proc.readAllStandardError());
    output=proc.readAllStandardOutput();
    return {};
}

// Anchor all reads, backups and replacements to one open directory. Never
// follow a link supplied by the filesystem being edited.
struct Directory {
    int fd=-1;
    Directory()=default;
    Q_DISABLE_COPY(Directory)
    ~Directory() { if (fd>=0) ::close(fd); }

    bool descend(const QString &path,bool local)
    {
        fd=::open("/",O_DIRECTORY|O_CLOEXEC|O_RDONLY);
        for (const auto &part:path.split(u'/',Qt::SkipEmptyParts)) {
            if (fd<0 || part==u"."_s || part==u".."_s) return false;
            int child=::openat(fd,QFile::encodeName(part).constData(),O_DIRECTORY|O_CLOEXEC|O_RDONLY|O_NOFOLLOW);
            ::close(fd);
            fd=child;
        }
        if (fd<0) return false;
        if (local) return true;
        struct stat here{},live{};
        if (::fstat(fd,&here)!=0) return false;
        for (auto name:{"/","/etc","/boot","/boot/efi","/usr"}) {
            if (::stat(name,&live)==0 && live.st_dev==here.st_dev) return false;
        }
        return true;
    }

    bool read(const QByteArray &name,QByteArray &bytes,struct stat &metadata) const
    {
        const int handle=::openat(fd,name.constData(),O_NOFOLLOW|O_NONBLOCK|O_RDONLY|O_CLOEXEC);
        if (handle<0) return false;
        QFile file;
        if (!file.open(handle,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)) {
            ::close(handle);
            return false;
        }
        if (::fstat(handle,&metadata)!=0 || !S_ISREG(metadata.st_mode) || metadata.st_nlink!=1) return false;
        bytes=file.read(32*1024*1024+1);
        return file.error()==QFile::NoError && bytes.size()<=32*1024*1024 && !bytes.isEmpty()
            && bytes.isValidUtf8() && !bytes.contains('\0');
    }

    bool replace(const QByteArray &name,const QByteArray &bytes,const struct stat &meta,bool backup=false) const
    {
        const auto temp=QUuid::createUuid().toString(QUuid::Id128).toLatin1();
        const int out=::openat(fd,temp.constData(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        if (out<0) return false;
        bool ok=::write(out,bytes.constData(),bytes.size())==bytes.size()
            && (backup || (::fchown(out,meta.st_uid,meta.st_gid)==0 && ::fchmod(out,meta.st_mode&0777)==0))
            && ::fsync(out)==0;
        if (::close(out)!=0) ok=false;
        if (ok && ::renameat(fd,temp.constData(),fd,name.constData())==0) {
            ::fsync(fd);
            return true;
        }
        ::unlinkat(fd,temp.constData(),0);
        return false;
    }
};
}

ActionReply Helper::probe(QVariantMap)
{
    QByteArray data;
    const auto error=run(u"/usr/bin/os-prober"_s,{},data,150000);
    if (!error.isEmpty()) return failed(error);
    QVariantList systems;
    QMap<QString,QString> uuids;
    for (const auto &line:QString::fromUtf8(data).split(u'\n',Qt::SkipEmptyParts)) {
        const auto fields=line.split(u':');
        if (fields.size()<4) continue;
        const auto device=fields.first().section(u'@',0,0);
        if (!device.startsWith(u"/dev/"_s) || !QFileInfo(device).canonicalFilePath().startsWith(u"/dev/"_s)) continue;
        if (!uuids.contains(device)) {
            QByteArray uuid;
            if (!run(grubProbeExePath(),{u"--target=fs_uuid"_s,u"--device"_s,device},uuid,5000).isEmpty()) uuid.clear();
            uuids.insert(device,QString::fromUtf8(uuid.trimmed()));
        }
        const auto id=proberKey(fields.first(),uuids.value(device));
        systems.append(QVariantMap{{u"record"_s,line},{u"uuid"_s,id}});
    }
    ActionReply reply;
    reply.addData(u"systems"_s,QJsonDocument::fromVariant(systems).toJson(QJsonDocument::Compact));
    return reply;
}

ActionReply Helper::environment(QVariantMap args)
{
    const auto root=args.value(u"root"_s).toString();
    const auto relative=args.value(u"relative"_s).toString();
    const bool local=root==u"/"_s;
    const bool menu=relative.endsWith(u".cfg"_s);
    const bool burg=relative.endsWith(u"/burg"_s) || relative.endsWith(u"/burg.cfg"_s);
    const QStringList allowed{u"etc/default/grub"_s,u"etc/default/burg"_s,u"boot/grub/grub.cfg"_s,
        u"boot/grub2/grub.cfg"_s,u"boot/burg/burg.cfg"_s,u"grub/grub.cfg"_s,u"grub2/grub.cfg"_s,u"burg/burg.cfg"_s};
    const QStorageInfo volume(root);
    if (!allowed.contains(relative) || root.contains(QChar::Null) || root.isEmpty() || root!=QFileInfo(root).canonicalFilePath()
        || (local && relative!=u"etc/default/burg"_s && relative!=u"boot/burg/burg.cfg"_s)
        || (!local && (root!=volume.rootPath() || !volume.device().startsWith("/dev/"))))
        return failed(i18n("Invalid boot device."));
    QLockFile lock(grubConfigPath()+u".kcm.lock"_s);
    if (!lock.tryLock()) return failed(i18n("Another GRUB update is in progress."));
    Directory dir;
    const auto path=QDir(root).filePath(relative);
    const auto name=QFile::encodeName(QFileInfo(path).fileName());
    const QByteArray backup=name+".kcm-backup";
    struct stat metadata{};
    QByteArray old;
    if (!dir.descend(QFileInfo(path).absolutePath(),local) || !dir.read(name,old,metadata)) return failed(path);
    ActionReply reply;
    if (args.value(u"generate"_s).toBool()) {
        if (!local || !menu || !burg) return failed(path);
        QByteArray generated;
        const auto error=run(u"/usr/sbin/burg-mkconfig"_s,{},generated,150000);
        if (!error.isEmpty()) return failed(error);
        if (generated.isEmpty() || !generated.isValidUtf8() || generated.size()>32*1024*1024) return failed(path);
        reply.addData(u"data"_s,generated);
        return reply;
    }
    if (!args.contains(u"data"_s)) {
        QByteArray previous;
        if (dir.read(backup,previous,metadata)) reply.addData(u"backup"_s,previous);
        reply.addData(u"data"_s,old);
        return reply;
    }
    const auto bytes=args.value(u"data"_s).toByteArray();
    if (bytes.size()>32*1024*1024 || bytes.trimmed().isEmpty() || !bytes.isValidUtf8() || bytes.contains('\0')) return failed(path);
    if (local && !menu) {
        QByteArray safe;
        const auto changes=QJsonDocument::fromJson(args.value(u"changes"_s).toByteArray());
        if (!changes.isObject() || !burgDefaults(old,changes.object(),safe) || safe!=bytes) return failed(path);
    }
    const auto checker=burg && QFileInfo(u"/usr/bin/burg-script-check"_s).isExecutable()
        ? u"/usr/bin/burg-script-check"_s : u"/usr/bin/"_s + grubTool(u"script-check"_s);
    const auto text=QString::fromUtf8(bytes);
    auto error=BootMenu::validate(text,menu?checker:u"/bin/sh"_s);
    if (!error.isEmpty()) return failed(error);
    if (menu) {
        const QRegularExpression kernel(u"^[ \\t]*linux(?:efi|16)?\\s+"_s,QRegularExpression::MultilineOption);
        const auto doc=BootMenu::parse(text);
        const QRegularExpression entry(u"^[ \\t]*menuentry\\s+"_s,QRegularExpression::MultilineOption);
        if (!doc.error.isEmpty() || doc.items.isEmpty() || !text.contains(entry) || (QString::fromUtf8(old).contains(kernel) && !text.contains(kernel)))
            return failed(i18n("Invalid boot entry"));
    }
    QByteArray current;
    if (BootMenu::digest(old)!=args.value(u"revision"_s).toByteArray() || !dir.read(name,current,metadata) || current!=old)
        return failed(i18n("GRUB settings changed on disk. Reload before saving."));
    if (!dir.replace(backup,old,metadata,true) || !dir.replace(name,bytes,metadata)) return failed(path);
    return reply;
}
