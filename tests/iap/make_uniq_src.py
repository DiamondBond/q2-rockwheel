#!/usr/bin/env python3
# The parts of apps/tagcache.c that keep a search's names given once, taken
# out of the tree as they are, for the database stand-in of tests/iap's
# test_iap_db: add_uniqbuf() and what sets its room up, and the names' bits,
# the song of a search's last name and a pass over a window of the names,
# where the tree has them.
#
#   python3 -I tests/iap/make_uniq_src.py <apps/tagcache.c> <out.c>

import sys

def block(src, head):
    """from the line head to the first line that closes it at its start"""
    starts = [i for i, l in enumerate(src) if l == head]
    if len(starts) != 1:
        sys.exit(f'make_uniq_src.py: {len(starts)} lines "{head}"')
    i = starts[0]
    end = next(k for k in range(i, len(src)) if src[k] == '}')
    return '\n'.join(src[i:end + 1]) + '\n'

def define(src, name, required=True):
    found = [i for i, l in enumerate(src)
             if l.startswith(f'#define {name} ') or l.startswith(f'#define {name}(')]
    if len(found) != 1:
        if not required and not found:
            return ''
        sys.exit(f'make_uniq_src.py: {len(found)} #define {name}')
    i = found[0]
    out = [src[i]]
    while out[-1].endswith('\\'):
        i += 1
        out.append(src[i])
    return '\n'.join(out) + '\n'

with open(sys.argv[1]) as f:
    src = f.read().split('\n')
parts = [f'/* taken out of {sys.argv[1]} by tests/iap/make_uniq_src.py */\n']
parts.append(define(src, 'TAGCACHE_UNIQUE_TAGS'))
parts.append(define(src, 'TAGCACHE_IS_UNIQUE'))
heads = ['static bool add_uniqbuf(struct tagcache_search *tcs, uint32_t id)',
         'void tagcache_search_set_uniqbuf(struct tagcache_search *tcs,']
optional = ['static bool add_uniqbits(struct tagcache_search *tcs, uint32_t seek)',
            'void tagcache_search_set_uniqbits(struct tagcache_search *tcs,',
            'int32_t tagcache_search_song(const struct tagcache_search *tcs)',
            'void tagcache_search_pass(struct tagcache_search *tcs, void *bits,']
for head in optional[:1]:
    if head in src:
        parts.append(block(src, head))
for head in heads:
    parts.append(block(src, head))
for head in optional[1:]:
    if head in src:
        parts.append(block(src, head))
with open(sys.argv[2], 'w') as f:
    f.write('\n'.join(parts))
