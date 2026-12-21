#!/bin/sh

emit() {
    printf '%s\t%s\n' "$1" "$2"
}

fail() {
    emit STATUS "$*"
    exit 1
}

run() {
    "$@" <> "${command_input:-/dev/null}" &
    command_pid=$!
    wait "$command_pid"
    status=$?
    command_pid=
    return "$status"
}

stop_child() {
    if [ -n "$1" ]; then
        kill "$1" 2>/dev/null
        wait "$1" 2>/dev/null
    fi
}

cleanup() {
    trap '' HUP INT TERM
    stop_child "$command_pid"
    if [ "$wifi_started" = yes ]; then
        wifi_deconfigure
        stop_child "$radio_pid"
        ifconfig wlan0 down
    fi
    if [ -n "$bt_power" ]; then
        stop_child "$audio_pid"
        stop_child "$bluez_pid"
        hciconfig hci0 down
        stop_child "$radio_pid"
        printf '0\n' > "$bt_power"
    fi
    if [ -n "$work_dir" ]; then
        rm -f "$work_dir"/wlan0 "$work_dir"/wifi.conf "$work_dir"/results \
            "$work_dir"/bt-input "$work_dir"/paired
        rmdir "$work_dir"
    fi
}

wifi() {
    run wpa_cli -p "${wifi_control:-$work_dir}" -i wlan0 "$@"
}

wifi_config_header() {
    printf 'ctrl_interface=%s\nupdate_config=0\n' "$work_dir"
}

wifi_deconfigure() {
    if [ "$dhcp_started" = yes ]; then
        [ -z "$dhcp_script" ] || interface=wlan0 "$dhcp_script" deconfig >&2
        ip -4 route flush dev wlan0 >&2
        dhcp_started=
    fi
}

wifi_assign_ip() {
    dhcp_started=yes
    if [ -n "$dhcp_script" ]; then
        run udhcpc -i wlan0 -s "$dhcp_script" -f -n -q -t 4 -T 2 >&2 || return 1
    else
        run udhcpc -i wlan0 -f -n -q -t 4 -T 2 >&2 || return 1
    fi
    run ifconfig wlan0 > "$result_file" || return 1
    wifi_ip=$(awk '/inet / { sub(/^addr:/, "", $2); print $2; exit }' "$result_file")
    [ -n "$wifi_ip" ] && [ "$wifi_ip" != 0.0.0.0 ]
}

wifi_restore_profile() {
    [ "$has_saved_networks" = yes ] || {
        emit STATUS 'No saved Wi-Fi networks'
        return
    }
    emit STATUS 'Connecting to saved Wi-Fi'
    attempt=0
    while [ "$attempt" -lt 12 ]; do
        wifi status > "$result_file" 2>&1
        if grep -qx 'wpa_state=COMPLETED' "$result_file"; then
            saved_bssid=$(sed -n 's/^bssid=//p' "$result_file")
            if [ -n "$saved_bssid" ] && wifi_assign_ip; then
                emit LINK "$saved_bssid"
                emit STATUS "IPv4: $wifi_ip"
                return
            fi
            wifi_deconfigure
            break
        fi
        attempt=$((attempt + 1))
        sleep 1
    done
    emit STATUS 'Saved Wi-Fi not available'
}

wifi_start() {
    for script in /usr/share/udhcpc/default.script /etc/udhcpc/default.script; do
        if [ -x "$script" ]; then
            dhcp_script=$script
            break
        fi
    done
    for wifi_control in /run/wpa_supplicant /var/run/wpa_supplicant /tmp/wpa_supplicant; do
        [ -S "$wifi_control/wlan0" ] || continue
        if wifi ping > "$result_file" 2>/dev/null && grep -qx PONG "$result_file"; then
            wifi status > "$result_file" 2>&1
            existing_address=$(sed -n 's/^bssid=//p' "$result_file")
            if grep -qx 'wpa_state=COMPLETED' "$result_file" && [ -n "$existing_address" ]; then
                emit LINK "$existing_address"
                emit STATUS 'Using system Wi-Fi'
            else
                emit STATUS 'Wi-Fi managed by DISC'
            fi
            return
        fi
    done
    wifi_control=$work_dir
    if command -v rfkill >/dev/null 2>&1; then
        run rfkill unblock wifi >&2 || :
    fi
    run ifconfig wlan0 up >&2 || fail 'Cannot bring wlan0 up.'
    wifi_started=yes
    wifi_config_header > "$work_dir/wifi.conf"
    stock_profile=/usr/data/wpa_supplicant.conf
    if [ -r "$stock_profile" ] &&
        grep -Eq '^[[:space:]]*network[[:space:]]*=' "$stock_profile"; then
        if awk '!/^[[:space:]]*(ctrl_interface|update_config)[[:space:]]*=/' "$stock_profile" \
            >> "$work_dir/wifi.conf"; then
            has_saved_networks=yes
        else
            wifi_config_header > "$work_dir/wifi.conf"
        fi
    fi
    wpa_supplicant -i wlan0 -c "$work_dir/wifi.conf" </dev/null >&2 &
    radio_pid=$!

    attempt=0
    while [ "$attempt" -lt 10 ]; do
        kill -0 "$radio_pid" 2>/dev/null || fail 'Wi-Fi service failed to start.'
        if wifi ping > "$result_file" 2>/dev/null && grep -qx PONG "$result_file"; then
            wifi_restore_profile
            return
        fi
        attempt=$((attempt + 1))
        sleep 1
    done
    fail 'Wi-Fi control interface unavailable.'
}

wifi_scan() {
    wifi scan > "$result_file" 2>&1
    if ! grep -Eq '^(OK|FAIL-BUSY)$' "$result_file"; then
        emit STATUS 'Wi-Fi scan failed'
        return
    fi
    sleep 5
    if ! wifi scan_results > "$result_file" 2>&1 || ! grep -q '^bssid' "$result_file"; then
        emit STATUS 'Wi-Fi scan results unavailable'
        return
    fi
    awk -F '\t' 'NR > 1 && NF == 5 && length($1) == 17 && length($5) {
        print "ROW\t" $1 "\t" $4 "\t" $5
        if (++count == 32) exit
    }' "$result_file"
    emit STATUS 'Select a network'
}

wifi_connect() {
    case "$ssid" in ''|*[!0-9a-f]*) emit STATUS 'Invalid Wi-Fi network'; return ;; esac
    if [ "$wifi_started" != yes ]; then
        emit STATUS 'Wi-Fi managed by DISC. Connect in system settings.'
        return
    fi
    wifi_deconfigure
    emit LINK ''
    {
        wifi_config_header
        printf 'network={\nssid=%s\nbssid=%s\n' "$ssid" "$address"
        if [ -z "$password" ]; then
            printf 'key_mgmt=NONE\n'
        elif [ "${#password}" -eq 64 ]; then
            printf 'key_mgmt=WPA-PSK\npsk=%s\n' "$password"
        else
            printf 'key_mgmt=WPA-PSK\npsk="%s"\n' "$password"
        fi
        printf '}\n'
    } > "$work_dir/wifi.conf"
    password=
    if wifi reconfigure > "$result_file" 2>&1 && grep -qx OK "$result_file"; then
        wifi reconnect >&2
        attempt=0
        while [ "$attempt" -lt 20 ]; do
            wifi status > "$result_file" 2>&1
            if grep -qx 'wpa_state=COMPLETED' "$result_file" &&
                grep -Fixq "bssid=$address" "$result_file"; then
                if wifi_assign_ip; then
                    wifi_config_header > "$work_dir/wifi.conf"
                    emit LINK "$address"
                    emit STATUS "IPv4: $wifi_ip"
                    return
                fi
                emit STATUS 'Unable to get an IPv4 address'
                wifi_disconnect
                return
            fi
            attempt=$((attempt + 1))
            sleep 1
        done
    fi
    wifi_disconnect
    emit STATUS 'Connection failed. Check the password.'
}

wifi_disconnect() {
    if [ "$wifi_started" != yes ]; then
        emit STATUS 'Disconnect Wi-Fi in the system settings.'
        return 1
    fi
    wifi_config_header > "$work_dir/wifi.conf"
    wifi disconnect >&2
    wifi_deconfigure
    emit LINK ''
}

bluetooth_start() {
    bt_patch=/lib/firmware/bt_bcm/BCM4343A1_001.002.009.1026.1055.hcd
    [ -r "$bt_patch" ] || fail 'DISC Bluetooth firmware missing.'
    if pidof bluetoothd bluealsa brcm_patchram_plus hciattach >/dev/null; then
        fail 'Bluetooth is already managed by another process.'
    fi
    mkfifo "$work_dir/bt-input" || fail 'Cannot prepare Bluetooth control.'
    for device in /sys/class/rfkill/rfkill*; do
        [ -r "$device/type" ] && [ -r "$device/name" ] || continue
        [ "$(cat "$device/type")" = bluetooth ] || continue
        case "$(cat "$device/name")" in hci[0-9]*) continue ;; esac
        bt_power=$device/state
        break
    done
    [ -n "$bt_power" ] || fail 'Bluetooth power control unavailable.'
    printf '0\n' > "$bt_power" || fail 'Cannot reset Bluetooth power.'
    sleep 1
    printf '1\n' > "$bt_power" || fail 'Cannot power on Bluetooth.'
    sleep 1
    brcm_patchram_plus --enable_hci --no2bytes --tosleep 200000 --baudrate 3000000 \
        --patchram "$bt_patch" /dev/ttyS0 </dev/null >&2 &
    radio_pid=$!

    attempt=0
    while [ "$attempt" -lt 20 ]; do
        kill -0 "$radio_pid" 2>/dev/null || fail 'Bluetooth firmware loader exited.'
        if run hciconfig hci0 up 2>/dev/null && run hciconfig hci0 version >/dev/null 2>&1; then
            break
        fi
        attempt=$((attempt + 1))
        sleep 1
    done
    [ "$attempt" -lt 20 ] || fail 'Bluetooth controller did not start.'
    command_input=$work_dir/bt-input
    /usr/project/bluetoothd -n --noplugin=sap --plugin=a2dp,avrcp --mode=source </dev/null >&2 &
    bluez_pid=$!
    attempt=0
    while [ "$attempt" -lt 8 ]; do
        if bt show > "$result_file" && grep -q '^Controller ' "$result_file"; then
            bt power on >&2 || fail 'Cannot enable Bluetooth adapter.'
            bluealsa -S --device=hci0 --profile=a2dp-source --codec=sbc --initial-volume=48 </dev/null >&2 &
            audio_pid=$!
            return
        fi
        kill -0 "$bluez_pid" 2>/dev/null || fail 'Bluetooth service failed to start.'
        attempt=$((attempt + 1))
        sleep 1
    done
    fail 'Bluetooth adapter not found.'
}

bt() {
    run bluetoothctl --timeout 3 "$@"
}

bluetooth_scan() {
    run bluetoothctl --timeout 9 scan on > "$result_file" 2>&1
    if ! grep -Eq 'Discovery started|Discovering: yes|InProgress' "$result_file"; then
        emit STATUS 'Bluetooth discovery failed'
        return
    fi
    if ! bt devices > "$result_file" 2>&1; then
        emit STATUS 'Bluetooth device list unavailable'
        return
    fi
    bt paired-devices > "$work_dir/paired" 2>&1
    awk 'FILENAME == ARGV[1] { if ($1 == "Device") paired[$2] = 1; next }
    /^Device [[:xdigit:]:]+ / {
        address = $2
        sub(/^Device [^ ]+ /, "")
        gsub(/[[:cntrl:]]/, " ")
        print "ROW\t" address "\t" (paired[address] ? "paired" : "-") "\t" $0
        if (++count == 32) exit
    }' "$work_dir/paired" "$result_file"
    emit STATUS 'Select a device'
}

bluetooth_connect() {
    if [ -n "$bt_link" ] && [ "$bt_link" != "$address" ]; then
        next_address=$address
        address=$bt_link
        bluetooth_disconnect || return
        address=$next_address
    fi

    bt info "$address" > "$result_file" 2>&1
    if grep -q 'Connected: yes' "$result_file"; then
        bt_link=$address
        emit LINK "$address"
        emit STATUS 'Connected'
        return
    fi

    # 已配对设备直接连接，不要先走配对流程。
    run bluetoothctl --timeout 15 connect "$address" >&2
    bt info "$address" > "$result_file" 2>&1
    if grep -q 'Connected: yes' "$result_file"; then
        bt_link=$address
        emit LINK "$address"
        emit STATUS 'Connected'
        return
    fi

    # 连不上时再看配对状态；已配对的不重复配对。
    if ! grep -q 'Paired: yes' "$result_file"; then
        run bluetoothctl --agent NoInputNoOutput --timeout 25 pair "$address" >&2
        bt info "$address" > "$result_file" 2>&1
        if ! grep -q 'Paired: yes' "$result_file"; then
            emit STATUS 'Pairing failed. Check pairing mode.'
            return
        fi
        run bluetoothctl --timeout 15 connect "$address" >&2
        bt info "$address" > "$result_file" 2>&1
    fi

    if grep -q 'Connected: yes' "$result_file"; then
        bt_link=$address
        emit LINK "$address"
        emit STATUS 'Connected'
    else
        emit STATUS 'Paired, but connection failed'
    fi
}

bluetooth_disconnect() {
    bt disconnect "$address" >&2
    if bt info "$address" > "$result_file" 2>&1 && grep -q 'Connected: no' "$result_file"; then
        bt_link=
        emit LINK ''
        emit STATUS 'Disconnected'
    else
        emit STATUS 'Bluetooth disconnect failed'
        return 1
    fi
}

case "$1" in wifi|bluetooth) ;; *) exit 2 ;; esac
export LC_ALL=C
umask 077
trap 'cleanup >&2' EXIT
trap 'exit 1' HUP INT TERM
work_dir=$(mktemp -d /tmp/fiio-disc-podcasts-radio.XXXXXX) || fail 'Cannot create temporary directory.'
result_file=$work_dir/results
separator=$(printf '\t')
mode=$1

"${mode}_start"
emit READY ''
while IFS="$separator" read -r operation address ssid password; do
    case "$address" in ''|??:??:??:??:??:??) ;; *) continue ;; esac
    case "$address" in *[!0-9a-fA-F:]*) continue ;; esac
    case "$operation" in
        scan) "${mode}_scan" ;;
        connect) "${mode}_connect" ;;
        disconnect)
            if "${mode}_disconnect" && [ "$mode" = wifi ]; then
                emit STATUS 'Disconnected'
            fi
            ;;
    esac
    emit DONE ''
done
