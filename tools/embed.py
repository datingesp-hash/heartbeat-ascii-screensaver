#!/usr/bin/env python3
"""Mete shaders/scene.glsl (con el árbol de vasos de tools/vessels.py) en build/scene.h como cadena de C."""
import subprocess, sys, json, os
here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, '..', 'shaders', 'scene.glsl')).read()
vess = subprocess.run([sys.executable, os.path.join(here, 'vessels.py')], capture_output=True, text=True, check=True).stdout
src = src.replace('#include "vessels"\n', vess)
print('static const char *FS_SCENE =')
for line in src.splitlines(True):
    print(json.dumps(line))
print(';')
