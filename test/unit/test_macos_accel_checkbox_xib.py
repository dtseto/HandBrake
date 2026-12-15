#!/usr/bin/env python3
"""Check the acceleration control uses native checkbox behavior in the XIB."""
from pathlib import Path
import xml.etree.ElementTree as ET

xib = Path(__file__).resolve().parents[2] / "macosx/Base.lproj/HBFiltersViewController.xib"
root = ET.parse(xib).getroot()
cell = root.find('.//button[@id="AB12-CD34-EF56"]/buttonCell')
assert cell is not None and cell.get("type") == "check"
behavior = cell.find("behavior")
assert behavior is not None
for key in ("changeContents", "doesNotDimImage", "lightByContents"):
    assert behavior.get(key) == "YES", f"checkbox missing {key}"
print("PASS: acceleration XIB control has native checkbox behavior")
