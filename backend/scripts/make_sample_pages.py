"""Generate synthetic test pages:  python scripts/make_sample_pages.py  ->  ../samples/*.png"""
import sys
from pathlib import Path

import cv2

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from services.synthetic import make_demo_spread, make_demo_story_page  # noqa: E402

out = ROOT.parent / "samples"
out.mkdir(exist_ok=True)
cv2.imwrite(str(out / "sample_page_rtl.png"), make_demo_story_page())
cv2.imwrite(str(out / "sample_spread_rtl.png"), make_demo_spread())
print(f"wrote samples to {out}")
