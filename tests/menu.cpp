// SPDX-License-Identifier: GPL-3.0-or-later
#include "menu.h"
#include "assets.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <archive.h>
#include <archive_entry.h>

using namespace Qt::StringLiterals;
using namespace BootMenu;
#define CHECK(cond) do { if (!(cond)) qFatal("Check failed at line %d: %s", __LINE__, #cond); } while (false)

static void archiveFixture(const QString &path,const char *member)
{
    auto *writer=archive_write_new();
    archive_write_set_format_zip(writer);
    CHECK(archive_write_open_filename(writer,QFile::encodeName(path).constData())==ARCHIVE_OK);
    for (auto *name:{"pack/theme.txt",member}) {
        auto *entry=archive_entry_new();
        archive_entry_set_pathname(entry,name);
        archive_entry_set_size(entry,4);
        archive_entry_set_filetype(entry,AE_IFREG);
        archive_entry_set_perm(entry,0644);
        CHECK(archive_write_header(writer,entry)==ARCHIVE_OK);
        CHECK(archive_write_data(writer,"test",4)==4);
        archive_entry_free(entry);
    }
    CHECK(archive_write_close(writer)==ARCHIVE_OK);
    archive_write_free(writer);
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    CHECK(!validLayout(R"({"version":1,"items":[{"key":"submenu:test:0","children":false}],"scripts":[]})"));
    CHECK(!validLayout(R"({"version":1,"items":[],"scripts":[{"name":"10_linux","disabled":"false"}]})"));
    CHECK(!validLayout(R"({"version":1,"items":[{"key":"custom:a","rename":"abc"}],"scripts":[]})"));
    CHECK(validLayout(R"({"version":1,"items":[{"key":"custom:a","rename":"abc","edit":"true"}],"scripts":[]})"));
    const auto single = parse(u"menuentry 'Kernel' --class '{test}' ${menuentry_id_option} 'id with spaces' { echo ${root}; }"_s);
    CHECK(single.error.isEmpty() && hasEntry(single.items, u"id with spaces"_s));
    CHECK(code(single.items.first().toObject()).trimmed() == u"echo ${root};"_s);
    CHECK(!parse(u"menuentry 'Unfinished' # { }"_s).error.isEmpty());
    const auto proxy = parse(QStringLiteral(R"(### BEGIN /etc/grub.d/31_linux_proxy ###
submenu "Advanced options"{
menuentry "B1ackOS GNU/Linux" --class b1ack $menuentry_id_option 'linux' {
 linux /vmlinuz
}
menuentry 'Rescue {kernel}' --id=rescue{
 linux /vmlinuz single
}
}
### END /etc/grub.d/31_linux_proxy ###
)"));
    CHECK(proxy.error.isEmpty() && proxy.items.size()==1);
    CHECK(hasEntry(proxy.items,u"Advanced options>linux"_s));
    CHECK(hasEntry(proxy.items,u"Advanced options>rescue"_s));
    CHECK(hasEntry(proxy.items,u"Advanced options>Rescue {kernel}"_s));
    const auto dualBoot = parse(uR"(### BEGIN /etc/grub.d/10_linux ###
menuentry 'B1ackOS' --id b1ack {
 linux /vmlinuz-7.3.7+deb14-amd64
}
### END /etc/grub.d/10_linux ###
### BEGIN /etc/grub.d/30_os-prober ###
menuentry 'Windows Boot Manager (on /dev/sdb1)' --class windows $menuentry_id_option 'osprober-efi-ABCD-1234' {
 search --no-floppy --fs-uuid --set=root ABCD-1234
 chainloader /EFI/Microsoft/Boot/bootmgfw.efi
}
### END /etc/grub.d/30_os-prober ###
)"_s);
    CHECK(dualBoot.error.isEmpty() && dualBoot.items.size() == 2);
    auto order = rules(dualBoot.items);
    auto windows = order.takeAt(1).toObject();
    windows.insert(u"rename"_s, u"Windows 11"_s);
    order.prepend(windows);
    QString dualError;
    const auto reordered = render(dualBoot, merge(dualBoot.items, order, dualError), dualError);
    CHECK(dualError.isEmpty() && reordered.contains(u"Windows 11"_s));
    CHECK(reordered.indexOf(u"Windows 11"_s) < reordered.indexOf(u"B1ackOS"_s));
    CHECK(reordered.count(u"chainloader /EFI/Microsoft/Boot/bootmgfw.efi"_s) == 1);
    CHECK(hasEntry(parse(reordered).items, u"osprober-efi-ABCD-1234"_s));
    CHECK(!parse(u"submenu \"Broken\"\nmenuentry 'Next' { true; }"_s).error.isEmpty());
    const auto source = QStringLiteral(R"(### BEGIN /etc/grub.d/10_linux ###
set default=0
submenu 'Test' --id=group {
  menuentry 'OS' --id kernel {
    echo "}" # }
    linux /vmlinuz-1 root=${root}
  }
}
### END /etc/grub.d/10_linux ###
### BEGIN /etc/grub.d/35_firmware ###
if [ "$grub_platform" = efi ]; then
 menuentry 'UEFI' --id fw { fwsetup; }
fi
### END /etc/grub.d/35_firmware ###
)");
    const auto doc = parse(source);
    CHECK(doc.error.isEmpty() && doc.items.size()==2);
    auto saved=rules(doc.items);
    auto fw=saved.takeAt(1).toObject();
    fw.insert(u"rename"_s,u"Test's setup"_s);
    saved.prepend(fw);
    auto newer=source;
    newer.replace(u"vmlinuz-1"_s,u"vmlinuz-2"_s);
    newer.replace(u"  menuentry"_s,u"  menuentry 'Added' --id new { linux /new; }\n  menuentry"_s);
    const auto fresh=parse(newer);
    QString error;
    const auto output=render(fresh,merge(fresh.items,saved,error),error);
    CHECK(error.isEmpty() && output.contains(u"/vmlinuz-2"_s) && !output.contains(u"/vmlinuz-1"_s));
    CHECK(output.contains(u"/new"_s) && output.indexOf(u"fi\n"_s)<output.indexOf(u"submenu"_s));
    const auto flat=parse(u"menuentry 'Updated' --id kernel { linux /vmlinuz; }"_s);
    CHECK(merge(flat.items,saved,error).size()==1);
    CHECK(!parse(u"menuentry 'Broken' {"_s).error.isEmpty());
    auto withSlot=saved;
    withSlot.append(QJsonObject{{u"key"_s,u"incoming:10_linux"_s}});
    auto added=source;
    added.replace(u"submenu 'Test'"_s,u"menuentry 'Newest' --id latest { linux /latest; }\nsubmenu 'Test'"_s);
    const auto future=parse(added);
    const auto placed=render(future,merge(future.items,withSlot,error),error);
    CHECK(error.isEmpty() && placed.count(u"/latest"_s)==1 && placed.indexOf(u"/latest"_s)>placed.indexOf(u"submenu"_s));
    saved.append(fw);
    merge(fresh.items,saved,error);
    CHECK(!error.isEmpty());
    error.clear();
    CHECK(render(doc,{},error).isEmpty() && !error.isEmpty());
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString path=dir.filePath(u"theme.zip"_s);
    archiveFixture(path,"pack/icons/linux.png");
    error.clear();
    const auto files=Assets::readArchive(path,error);
    CHECK(files.size()==2 && files.contains(u"icons/linux.png"_s));
    archiveFixture(path,"../escape");
    CHECK(Assets::readArchive(path,error).isEmpty() && !error.isEmpty());
    const QJsonObject install{{u"files"_s,Assets::encode(files)}};
    const auto request=QJsonDocument(QJsonObject{{u"kcm-test"_s,install}}).toJson();
    const QString target=dir.filePath(u"kcm-test"_s);
    {
        Assets::Transaction t;
        CHECK(t.apply(dir.path(),request).isEmpty());
        CHECK(QFile::exists(target+u"/theme.txt"_s));
    }
    CHECK(!QFile::exists(target));
    Assets::Transaction t;
    CHECK(t.apply(dir.path(),request).isEmpty());
    t.commit();
    CHECK(!t.apply(dir.path(),request).isEmpty());
    const QJsonObject remove{{u"remove"_s,true},{u"revision"_s,Assets::revision(target)}};
    CHECK(t.apply(dir.path(),QJsonDocument(QJsonObject{{u"kcm-test"_s,remove}}).toJson()).isEmpty());
    t.commit();
    CHECK(!QFile::exists(target));
}
