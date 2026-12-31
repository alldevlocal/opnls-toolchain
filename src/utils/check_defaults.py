#!/usr/bin/env python3
"""Warn when the configuration and the compiled-in fallback disagree.

A switch that boots without a configuration uses the addresses compiled into
src/firmware/opnls.c, so those have to match the configuration the image ships
with (config.txt, or the file CONFIG names on the make command line).  When
they drift apart a device that loses its configuration comes back on a
different address than the one documented, which is why the build points it
out instead of leaving it to be discovered in the field.

This check only warns; it never fails the build.
"""

import re
import sys

# Configuration keyword -> array holding the same value in src/firmware/opnls.c
CONFIG_KEYS = {
    "ip": "ownIP",
    "gw": "gatewayIP",
    "netmask": "netmask",
}


def read_config(path):
    """Return {keyword: value} for the address keywords in the configuration."""
    values = {}
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            fields = line.split()
            if len(fields) > 1 and fields[0] in CONFIG_KEYS:
                values[fields[0]] = fields[1]
    return values


def read_fallback(path):
    """Return {array name: dotted address} for the fallback arrays in the C file."""
    with open(path, encoding="utf-8", errors="replace") as handle:
        source = handle.read()
    values = {}
    for name in CONFIG_KEYS.values():
        match = re.search(r"\b%s\s*\[\s*\]\s*=\s*\{([^}]*)\}" % name, source)
        if not match:
            continue
        octets = []
        try:
            for field in match.group(1).split(","):
                field = field.strip()
                if field:
                    octets.append(int(field, 0))
        except ValueError:
            continue    # not a plain octet list; nothing sensible to compare
        if len(octets) == 4 and all(0 <= octet <= 255 for octet in octets):
            values[name] = ".".join(str(octet) for octet in octets)
    return values


def main(argv):
    if len(argv) != 3:
        sys.exit("usage: check_defaults.py CONFIG SOURCE")
    config_path, source_path = argv[1], argv[2]

    try:
        config = read_config(config_path)
        fallback = read_fallback(source_path)
    except OSError as error:
        print("warning: default addresses not checked: %s" % error,
              file=sys.stderr)
        return 0

    for keyword, array in CONFIG_KEYS.items():
        if keyword not in config or array not in fallback:
            continue
        value = config[keyword]
        if keyword == "ip" and value == "dhcp":
            continue    # no static address to compare
        if value != fallback[array]:
            print("%s: warning: %s is %s here but %s in %s"
                  % (config_path, keyword, value, fallback[array],
                     source_path), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
