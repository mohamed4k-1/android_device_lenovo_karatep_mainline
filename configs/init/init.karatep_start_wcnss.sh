#!/vendor/bin/sh
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

# Wait for modem remoteproc (4080000.remoteproc) to settle before starting
# WCNSS (a204000.remoteproc), avoiding the qcom-wcnss-pil sysmon race that
# causes wcn36xx hal_start to fail with fw status=38.
i=0
while [ "$i" -lt 30 ]; do
    for r in /sys/class/remoteproc/remoteproc*; do
        if [ -r "$r/name" ] && [ -r "$r/state" ]; then
            if [ "$(cat "$r/name")" = "4080000.remoteproc" ] &&
               [ "$(cat "$r/state")" = "running" ]; then
                exec /vendor/bin/sh /vendor/bin/init.mainline.qcom.start_remoteproc.sh a204000_remoteproc
            fi
        fi
    done
    i=$((i + 1))
    sleep 1
done

# Fallback so Wi-Fi is never left permanently stopped if modem never comes up.
exec /vendor/bin/sh /vendor/bin/init.mainline.qcom.start_remoteproc.sh a204000_remoteproc
