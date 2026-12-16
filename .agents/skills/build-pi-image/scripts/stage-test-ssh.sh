#!/usr/bin/env bash
# Run against the final LibreELEC rootfs before SquashFS packaging.
set -euo pipefail
root=${1:?}
public=${2:?}
unit="$root/usr/lib/systemd/system/sshd.service"
grep -Fxq 'ExecStart=/usr/sbin/sshd -D $SSH_ARGS' "$unit"
grep -Fxq 'ConditionKernelCommandLine=|ssh' "$unit"
# Keep the board's host key generation, service enablement and restart policy.
# Ignore persistent SSH_ARGS so an old profile cannot enable password login.
install -m 0644 "$public" "$root/etc/ssh/appliance-test.pub"
sed -i -e '/^ConditionKernelCommandLine=|ssh$/a ConditionPathExists=|/etc/ssh/appliance-test.pub' \
       -e 's@^ExecStart=.*@ExecStart=/usr/sbin/sshd -D -o AuthenticationMethods=publickey -o PasswordAuthentication=no -o KbdInteractiveAuthentication=no -o AuthorizedKeysFile=/etc/ssh/appliance-test.pub@' "$unit"
