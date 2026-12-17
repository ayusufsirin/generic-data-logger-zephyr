#!/usr/bin/env python3
"""Validate the generated Zephyr web configuration and allocation budget."""
import argparse
from pathlib import Path


def check_config(config_text, diagnostics=False, i2c=False):
    config = dict(line.split("=", 1) for line in config_text.splitlines()
                  if line.startswith("CONFIG_") and "=" in line)

    def require(name, expected):
        actual = config.get(name)
        if actual != expected:
            raise ValueError(f"{name}: expected {expected}, got {actual!r}")

    def integer(name):
        try:
            return int(config[name])
        except (KeyError, ValueError) as exc:
            raise ValueError(f"{name}: missing or invalid integer") from exc

    def minimum(name, limit):
        value = integer(name)
        if value < limit:
            raise ValueError(f"{name}: {value} < required {limit}")
        return value

    require("CONFIG_POWER_LOGGER_WEB_STATUS", "y")
    require("CONFIG_HTTP_SERVER", "y")
    require("CONFIG_HTTP_SERVER_RESOURCE_WILDCARD", "y")
    require("CONFIG_NET_LOG", "y")
    require("CONFIG_NET_IPV4", "y")
    if config.get("CONFIG_NET_IPV6") == "y":
        raise ValueError("CONFIG_NET_IPV6: must be disabled on IPv4-only AP builds")
    minimum("CONFIG_ZVFS_EVENTFD_MAX", 4)
    services = minimum("CONFIG_HTTP_SERVER_NUM_SERVICES", 1)
    clients = minimum("CONFIG_HTTP_SERVER_MAX_CLIENTS", 2)
    minimum("CONFIG_ZVFS_POLL_MAX", max(8, 1 + services + clients))
    minimum("CONFIG_NET_MAX_CONTEXTS", max(12, 3 + services + clients + 4))
    minimum("CONFIG_NET_MAX_CONN", 16)
    level = integer("CONFIG_NET_HTTP_SERVER_LOG_LEVEL")
    if level not in (3, 4):
        raise ValueError(f"HTTP log level {level}: expected INF or DBG")
    if diagnostics:
        require("CONFIG_NET_HTTP_SERVER_LOG_LEVEL", "4")
        require("CONFIG_NET_SHELL", "y")
        require("CONFIG_SHELL_BACKEND_SERIAL", "y")
    if i2c:
        require("CONFIG_I2C_SHELL", "y")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("--diagnostics", action="store_true")
    parser.add_argument("--i2c", action="store_true")
    args = parser.parse_args()
    try:
        check_config(args.config.read_text(), args.diagnostics, args.i2c)
    except ValueError as exc:
        parser.exit(1, f"FAIL: web configuration: {exc}\n")
    print("PASS: web configuration and socket/eventfd budget")


if __name__ == "__main__":
    main()
