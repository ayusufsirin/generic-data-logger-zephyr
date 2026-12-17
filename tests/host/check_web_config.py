"""Regression test for the generated HTTP resource-budget qualification gate."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
# Guard the dependency direction against a NET_SOCKETS/HTTP_SERVER cycle.
# Native HTTP_SERVER selects NET_SOCKETS; the app must not select HTTP_SERVER.
kconfig = (root / "app/Kconfig").read_text()
web = re.search(r"(?ms)^config POWER_LOGGER_WEB_STATUS\n(.*?)(?=^config )", kconfig).group(1)
assert not re.search(r"(?m)^\s*(select|imply)\s+", web)
assert "depends on POWER_LOGGER_WIFI_AP && HTTP_SERVER && HTTP_SERVER_RESOURCE_WILDCARD" in web

# Fragment values plus the generated numeric Kconfig values not present in it.
normal = (root / "app/configs/web_status.conf").read_text() + """
CONFIG_HTTP_SERVER_NUM_SERVICES=1
CONFIG_NET_HTTP_SERVER_LOG_LEVEL=3
"""
debug = normal + (root / "app/configs/web_diagnostics.conf").read_text() + (
    root / "app/configs/motion_bus_diag.conf").read_text() + """
CONFIG_NET_HTTP_SERVER_LOG_LEVEL=4
"""

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / ".config"

    def run(config, *args, ok=True, failure=None):
        path.write_text(config)
        result = subprocess.run(
            [sys.executable, str(root / "scripts/check-web-config.py"), str(path), *args],
            capture_output=True, text=True)
        assert (result.returncode == 0) == ok, (result.stdout, result.stderr)
        if failure:
            assert failure in result.stderr, result.stderr

    run(normal)
    run(debug, "--diagnostics", "--i2c")
    for key, value, expected in (
            ("CONFIG_POWER_LOGGER_WEB_STATUS", "n", "CONFIG_POWER_LOGGER_WEB_STATUS"),
            ("CONFIG_HTTP_SERVER_RESOURCE_WILDCARD", "n", "CONFIG_HTTP_SERVER_RESOURCE_WILDCARD"),
            ("CONFIG_ZVFS_EVENTFD_MAX", "1", "CONFIG_ZVFS_EVENTFD_MAX"),
            ("CONFIG_ZVFS_POLL_MAX", "3", "CONFIG_ZVFS_POLL_MAX"),
            ("CONFIG_NET_MAX_CONTEXTS", "6", "CONFIG_NET_MAX_CONTEXTS"),
            ("CONFIG_NET_MAX_CONN", "8", "CONFIG_NET_MAX_CONN"),
            ("CONFIG_NET_IPV6", "y", "CONFIG_NET_IPV6"),
            ("CONFIG_NET_HTTP_SERVER_LOG_LEVEL", "0", "HTTP log level")):
        run(normal + f"\n{key}={value}\n", ok=False, failure=expected)
    run(normal + "\nCONFIG_HTTP_SERVER_MAX_CLIENTS=8\n", ok=False,
        failure="CONFIG_ZVFS_POLL_MAX")
    run(normal, "--diagnostics", ok=False, failure="CONFIG_NET_HTTP_SERVER_LOG_LEVEL")
    run(debug.replace("CONFIG_I2C_SHELL=y", "CONFIG_I2C_SHELL=n"),
        "--diagnostics", "--i2c", ok=False, failure="CONFIG_I2C_SHELL")
print("PASS: HTTP allocation/logging gate rejects undersized and silent configurations")
