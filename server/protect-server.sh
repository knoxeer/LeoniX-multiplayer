#!/bin/sh
# Protection for the game server (run as root; safe to run again).
# Limits how many game packets one address may send. A player sends far fewer than the limit.
# The rest of the firewall (ufw) and the website on this machine are not touched.
set -e

cat > /etc/leonix-guard.nft <<'END'
# Re-created from scratch on every load.
table inet leonix_guard
delete table inet leonix_guard

table inet leonix_guard {
    set senders {
        type ipv4_addr
        size 65535
        flags dynamic
        timeout 1m
    }
    chain input {
        type filter hook input priority -10; policy accept;
        iif "lo" accept
        udp dport 27015 update @senders { ip saddr limit rate over 1000/second burst 2000 packets } counter drop
    }
}
END

cat > /etc/systemd/system/leonix-guard.service <<'END'
[Unit]
Description=LeoniX game port flood limit
After=network-pre.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/sbin/nft -f /etc/leonix-guard.nft
ExecStop=/usr/sbin/nft delete table inet leonix_guard

[Install]
WantedBy=multi-user.target
END

nft -c -f /etc/leonix-guard.nft
systemctl daemon-reload
systemctl enable leonix-guard >/dev/null 2>&1
systemctl restart leonix-guard
systemctl is-active leonix-guard
nft list table inet leonix_guard
