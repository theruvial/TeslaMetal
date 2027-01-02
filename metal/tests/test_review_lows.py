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

    def test_a_command_that_was_not_admitted_still_runs_its_scheduled_handlers(self):
        layer = read('TVKMetal.m')
        refused = layer[layer.index('@"command admission timeout"'):]
        refused = refused[:refused.index('[self releaseRecording];')]
        self.assertLess(refused.index('scheduledDone=YES;'), refused.index('for(MTLCommandBufferHandler block in scheduled)block(self);'))
        self.assertLess(refused.index('in scheduled)block(self);'), refused.index('in handlers)block(self);'))

    def test_the_drawable_ring_is_lent_under_a_lock(self):
        layer = read('TVKMetal.m')
        lend = layer[layer.index('- (TVTexture *)drawableImage:(MTLTextureDescriptor *)d{'):]
        lend = lend[:lend.index('CALayer<TVKDrawableLayer> *TVKMetalCreateLayer(')]
        self.assertLess(lend.index('@synchronized(self){'), lend.index('ring[i]'))

    def test_a_grid_that_is_not_a_multiple_is_not_refused_for_its_edge_boxes(self):
        compute = read('Compute.inc')
        self.assertIn('VALIDATE(n<=p->info[0]&&(box||!p->multiple||!(n%32)));', compute)
        threads = compute[compute.index('- (void)dispatchThreads:'):compute.index('- (void)dispatchThreadgroupsWithIndirectBuffer:')]
        self.assertLess(threads.index('(!p->multiple||!(l.width*l.height*l.depth%32))'), threads.index('[self encodeGroups:'))


if __name__ == '__main__':
    unittest.main()
