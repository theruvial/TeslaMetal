"""Objects the layer makes for a command must outlive it, also in a borrowed command (2027-01-01 review)."""
from pathlib import Path
import re
import unittest

METAL = Path(__file__).resolve().parent.parent


class Borrowed(unittest.TestCase):
    def test_a_borrowed_command_has_no_keep_list(self):
        s = (METAL / 'TVKMetal.m').read_text(encoding='utf8')
        body = s[s.index('- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences{'):]
        self.assertIn('c->keep=nil;c->inlineData=[NSMutableArray array];', body[:body.index('\n}')])

    def test_the_query_pool_of_a_visibility_pass_is_kept_by_a_borrowed_command_too(self):
        s = (METAL / 'Visibility.inc').read_text(encoding='utf8')
        made = s[s.index('TVQueries *p=[TVQueries new];'):s.index('[offsets appendBytes:&at length:8];')]
        self.assertIn('[(cmd->inlineData?:cmd->keep) addObject:p];', made)
        self.assertIsNone(re.search(r'\[cmd->keep addObject:p\]', made))

    def test_the_snapshot_of_a_framebuffer_fetch_is_kept_by_a_borrowed_command_too(self):
        s = (METAL / 'TVKMetal.m').read_text(encoding='utf8')
        snap = s[s.index('- (BOOL)snapshotFetches:(uint32_t)mask{'):]
        snap = snap[:snap.index('\n}\n')]
        self.assertIn('[(cmd->inlineData?:cmd->keep) addObject:s];', snap)
        self.assertNotIn('[cmd->keep addObject:s]', snap)

    def test_a_resumed_pass_gives_stencil_its_own_attachment(self):
        s = (METAL / 'TVKMetal.m').read_text(encoding='utf8')
        snap = s[s.index('- (BOOL)snapshotFetches:(uint32_t)mask{'):]
        snap = snap[:snap.index('\n}\n')]
        self.assertIn('.pStencilAttachment=passKind&2?&stencil:NULL', snap)
        self.assertIn('stencil=passStencil', snap)
        begin = (METAL / 'Pass.inc').read_text(encoding='utf8')
        self.assertIn('e->passStencil=stencil;', begin)
        self.assertNotIn('e->passDepth=stencil', begin)


if __name__ == '__main__':
    unittest.main()
