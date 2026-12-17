#!/bin/dash
echo "[P03-REAL] start"
/bin/udevadm --version; echo "[P03-REAL] udevadm_version_rc=$?"
/bin/systemd-hwdb --version; echo "[P03-REAL] systemd_hwdb_version_rc=$?"
/bin/udevadm --help >/dev/null 2>&1; echo "[P03-REAL] udevadm_help_rc=$?"
echo "[P03-REAL] done"
