"""Refresh the Qt Linguist catalog, including strings stored in library.xml."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

editor = Path(__file__).resolve().parents[1]
library = ET.parse(editor / 'src/conf/library.xml')
with tempfile.TemporaryDirectory() as tmp:
    keys = Path(tmp) / 'library.cpp'
    with keys.open('w', encoding='utf-8') as output:
        for entry in library.iter():
            source = entry.get('name' if entry.tag == 'category' else 'comment')
            if source:
                literal = json.dumps(source, ensure_ascii=False)
                print(f'QT_TRANSLATE_NOOP("BlockLibrary", {literal})', file=output)
    subprocess.run([sys.argv[1] if len(sys.argv) > 1 else 'lupdate', 'src', keys,
                    '-locations', 'none', '-no-obsolete', '-source-language', 'en',
                    '-target-language', 'zh_CN', '-ts', 'translations/tizi_zh_CN.ts'],
                   cwd=editor, check=True)
