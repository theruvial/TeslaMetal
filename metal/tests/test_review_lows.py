"""Small gaps the 2027-01-01 review found in the Metal layer. Source checks: this PC cannot build the layer."""
from pathlib import Path
import unittest

METAL = Path(__file__).resolve().parent.parent


def read(name):
    return (METAL / name).read_text(encoding='utf8')


class Lows(unittest.TestCase):
    def test_two_color_attachments_may_be_two_slices_of_one_image(self):
        begin = read('Pass.inc')
        self.assertIn('e->targets[j]==t->image&&e->attached[j]->level==t->level&&e->attached[j]->slice==t->slice', begin)

    def test_a_texture_copy_may_go_between_two_subresources_of_one_image(self):
        layer = read('TVKMetal.m')
        self.assertIn('(a->image!=b->image||a->level+sl!=b->level+dl||a->slice+ss!=b->slice+ds)&&', layer)


if __name__ == '__main__':
    unittest.main()
