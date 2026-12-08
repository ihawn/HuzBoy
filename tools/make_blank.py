#!/usr/bin/env python3
"""Blank (erased) save + settings area: 256 KB of 0xFF for 0x103C0000."""
import sys
open(sys.argv[1], 'wb').write(b'\xFF' * 0x40000)
