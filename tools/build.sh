#!/bin/bash
# Symos ICMP CHat Client
# version  : 0.4.0
# protocol : SYM1
#
# Known issues/errors:
#
# - If you get the ipv4 group range error:
#   sudo sysctl -w net.ipv4.ping_group_range="0 2147483647"
# - OR for permanent solution:
#   sudo echo 'net.ipv4.ping_group_range = 0 2147483647' | sudo tee /etc/sysctl.d/99-ping-group-range.conf
#
# Making QEMU use network Tap interface, for ICMP exposure.
# These steps will create Tap0 under (your) user's name (private):
#  sudo ip tuntap add tap0 mode tap user $USER && \
#  sudo ip addr add 10.0.2.1/24 dev tap0 && \
#  sudo ip link set tap0 up
#
# This interface is not permanent, a full host reboot will reset to default.

# compile
cc -O2 -Wall -o symchat symchat.c
