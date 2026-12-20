# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The idle clock's signs (wps.c draws them, with the time in 71-Nimbus-Clock, a minute after the light goes out
# while music plays on battery): the play sign and the battery, in two colours as stock 2.0.5 draws its clock, its
# greys as a checkerboard of ink. Drawn from geometric models fitted to stock's clock: a play triangle with
# rounded corners, two pixels across for each down to its point; a battery with cut corners and a nub, its charge a
# dark bar with a light band across its top and grey edges, ending in a dark rim, and the room left a grey
# outline. The charge and the room are drawn at the level by the firmware: the charge up to it, its end (the last
# END columns) at it, the room's outline from a column before it; the level even, so that the end's checkerboard
# falls as the rest's.
import numpy as np

PLAY = (35, 36)                 # the play sign's width and height
BODY = (68, 40)                 # the battery's case; its nub right of it, 4 px
NUB_ROWS = (13, 27)             # the nub's top and bottom rows
CHARGE = (60, 32)               # the room inside, 4 px in from the case's outer edge
END = 5                         # the charge's end, drawn at the level


def two_colours(level, phase):
    """levels 0-1 in ink, as stock's: a grey half the pixels, a checkerboard, ink where the column and row
    add up to phase's parity (each sign's own); darker ones more, lighter fewer"""
    h, w = level.shape
    r, c = np.mgrid[0:h, 0:w]
    first = (r + c) % 2 == phase
    threshold = np.where(first, np.where(r % 2 == 0, 0.125, 0.375), np.where(r % 2 == 0, 0.625, 0.875))
    return level > threshold


def rgba(ink):
    """ink in black, the rest transparent"""
    a = np.zeros(ink.shape + (4,), np.uint8)
    a[ink, 3] = 255
    return a


def inked(a, colour):
    """a picture's ink in a colour of its own: the dark look's"""
    out = a.copy()
    out[a[..., 3] > 0, :3] = colour
    return out


def play():
    w, h = PLAY
    ink = np.zeros((h, w), bool)
    for r in range(h):
        m = min(r, h - 1 - r)
        if m == 0:
            ink[r, 1:4] = True      # its rounded corners
        else:
            ink[r, :min(2 * m + 4, w)] = True
    return rgba(ink)


def battery():
    """the case and the nub"""
    w, h = BODY
    level = np.zeros((h, w + 4))
    level[0, 2:w - 2] = level[h - 1, 2:w - 2] = 1
    level[1, 1] = level[1, w - 2] = level[h - 2, 1] = level[h - 2, w - 2] = 1
    level[2:h - 2, 0] = level[2:h - 2, w - 1] = 1
    top, bottom = NUB_ROWS
    level[top, w - 1:w + 3] = level[bottom, w - 1:w + 3] = 1
    level[top + 1:bottom, w + 3] = 1
    # inside the nub, where the case's edge is open: grey edges, white within, darkening down its last rows
    level[top + 1:bottom - 1, [w - 1, w + 2]] = 0.5
    level[bottom - 6:bottom - 3, w:w + 2] = 0.5
    level[bottom - 3:bottom, w - 1:w + 3] = 1
    level[bottom - 3, w + 1] = level[bottom - 2, w] = 0.5
    return rgba(two_colours(level, 0))


def charge(w=CHARGE[0]):
    """the charge at its fullest: its body, its columns to be cut at the level, then its end"""
    h = CHARGE[1]
    rows = np.ones(h)
    rows[[1, h - 3, h - 2]] = 0.5
    rows[[5, 6]] = 0.5
    rows[2:5] = 0                  # the light band
    level = np.repeat(rows[:, None], w, 1)
    level[1:h - 1, 0] = 1           # its rounded left end
    level[[0, h - 1], 0] = 0
    level[2:7, 1] = level[h - 3:h - 1, 1] = 0.5
    level[1, 1] = 1
    level[h - 5, 1] = 0.5           # a lighter touch on its lower edge, at each end
    # the end: a dark rim, grey at its edge
    e = w - END
    level[7:h - 3, e + 3:] = 0.5
    level[[2, 4], e:e + 4] = [0, 1, 1, 1]
    level[[2, 4], w - 1] = 0
    level[3, e:] = 0.5
    level[[6, h - 2], e + 1:e + 4] = 1
    level[[6, h - 2], e + 4:] = 0
    level[h - 5, e + 1] = 0.5
    level[h - 1, e + 3:] = 0
    return rgba(two_colours(level, 1))


def room():
    """the room left: a dotted outline, open at its left, where the charge ends"""
    w, h = CHARGE
    ink = np.zeros((h, w), bool)
    ink[0, 0:w - 1:2] = ink[h - 1, 0:w - 1:2] = True
    ink[2:h - 1:2, w - 1] = True
    return rgba(ink)


def pictures(colour=(0, 0, 0)):
    """name -> the picture, (h, w, 4) uint8, its ink in colour"""
    return {name: inked(a, colour) for name, a in
            (('Idle Play.bmp', play()), ('Idle Battery.bmp', battery()), ('Idle Charge.bmp', charge()),
             ('Idle Room.bmp', room()))}
