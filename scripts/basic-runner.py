#!/usr/bin/env python3
"""Compatibility entry for the profile-aware basic runner."""
import runpy
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent/'boot'))
if '--profile' not in sys.argv:
    sys.argv.extend(['--profile','riscv-qemu'])
runpy.run_path(str(Path(__file__).resolve().parent/'boot'/'basic.py'),run_name='__main__')
