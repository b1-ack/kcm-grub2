#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run after tests/uefi.sh in the same disposable fixture.
set -eu
test -s efi.cfg
test -x build/bin/10_menu
mkdir -p iso/boot/grub
sed s/KCM-UEFI-OK/KCM-BIOS-OK/ efi.cfg >iso/boot/grub/grub.cfg
grub-mkimage -O i386-pc -o core.img -p '/boot/grub' biosdisk iso9660 normal serial halt test echo
cat /usr/lib/grub/i386-pc/cdboot.img core.img >iso/boot/grub/grub.img
genisoimage -quiet -R -b boot/grub/grub.img -no-emul-boot -boot-load-size 4 -boot-info-table -o test.iso iso
timeout 25 qemu-system-x86_64 -no-reboot -display none -serial file:bios.log -net none -accel tcg -m 192 -boot d -cdrom test.iso || test "$?" = 124
grep -a -q KCM-BIOS-OK bios.log
echo 'BIOS OK'
