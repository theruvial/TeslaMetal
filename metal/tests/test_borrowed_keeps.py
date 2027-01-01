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


if __name__ == '__main__':
    unittest.main()
