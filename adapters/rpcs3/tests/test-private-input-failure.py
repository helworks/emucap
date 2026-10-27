#!/usr/bin/env python3
"""Reuse actual Native config compilation seams for a distinct failure fixture."""
from pathlib import Path
import subprocess,sys
here=Path(__file__).resolve().parent
if not Path('/.dockerenv').is_file():raise SystemExit('Docker SDK fixture only')
script=(here/'test-private-input-config.sh').read_text()
program=script.split("<<'PY'\n",1)[1].rsplit('\nPY',1)[0]
old="here/'private_input_config_test.cpp'"
assert program.count(old)==1
program=program.replace(old,"here/'private_input_failure_test.cpp'")
subprocess.run([sys.executable,'-B','-',str(here),sys.argv[1]],input=program,text=True,check=True)
