#!/usr/bin/env python3
"""Verify that sims-legacy-android contains zero copyrighted game files, binaries, secrets, or private IPs."""
import os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BAD_EXT = (".exe", ".dll", ".so", ".apk", ".aab", ".far", ".iff", ".pak", ".bin", ".keystore", ".jks", ".idsig")
PATTERNS = [
    ("FORBIDDEN_PRIVATE_LAN_IP", re.compile(r"\b192\.168\.\d+\.\d+\b|\b10\.\d+\.\d+\.\d+\b")),
    ("FORBIDDEN_INTERNAL_HOST",  re.compile(r"\bGeekom\b", re.I)),
    ("FORBIDDEN_LIFTED_SYMBOL",  re.compile(r"\bsub_00[4-9a-f][0-9a-f]{5}\b")),
]

def main():
    files = subprocess.check_output(["git", "-C", ROOT, "ls-files", "--cached", "--others", "--exclude-standard"], text=True).splitlines()
    findings = []
    for rel in files:
        p = os.path.join(ROOT, rel)
        if not os.path.isfile(p):
            continue
        low = rel.lower()
        if any(low.endswith(e) for e in BAD_EXT):
            findings.append(f"FORBIDDEN_BINARY: {rel}")
            continue
        if rel == "tools/audit_clean_tree.py":
            continue
        try:
            txt = open(p, "r", encoding="utf-8", errors="ignore").read()
        except Exception:
            continue
        for label, rx in PATTERNS:
            m = rx.search(txt)
            if m:
                findings.append(f"{label}: {rel} ({m.group(0)!r})")
    if findings:
        print(f"AUDIT FAILED ({len(findings)} findings across {len(files)} files):")
        for f in findings:
            print("  -", f)
        sys.exit(1)
    print(f"AUDIT PASS ({len(files)} files clean)")

if __name__ == "__main__":
    main()
