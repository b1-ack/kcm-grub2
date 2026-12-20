#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run ONLY inside a disposable tests/integration.sh fixture.
set -eu
test -x build/bin/10_menu
test -f scripts/10_linux
test -f base
test ! -e grub.kcm-menu.json
mkdir -p esp/EFI/BOOT
cat >base <<'MENU'
serial --unit=0 --speed=115200
terminal_output serial
set timeout=0
set default="Advanced options>test"
menuentry 'First' --id first {
 echo WRONG-ENTRY
 halt
}
submenu "Advanced options"{
 menuentry 'Test' --id test {
  echo KCM-UEFI-OK
  halt
 }
}
MENU
echo '{"version":1,"items":[{"key":"submenu:10_linux:Advanced options:0","children":[{"key":"menuentry:test:0","rename":"New title"}]},{"key":"menuentry:first:0"}],"scripts":[]}' >grub.kcm-menu.json
build/bin/10_menu >efi.cfg
grep -q 'New title' efi.cfg
grub-mkstandalone -O x86_64-efi --locales="" --fonts="" --themes="" -o esp/EFI/BOOT/BOOTX64.EFI "boot/grub/grub.cfg=$PWD/efi.cfg"
cp /usr/share/OVMF/OVMF_VARS_4M.fd vars.fd
timeout 35 qemu-system-x86_64 -nodefaults -no-reboot -display none -serial file:efi.log -net none -machine q35,accel=tcg -m 384 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=vars.fd -drive file=fat:ro:esp,format=raw,readonly=on,if=virtio || test "$?" = 124
grep -a -q KCM-UEFI-OK efi.log
echo 'UEFI OK'
