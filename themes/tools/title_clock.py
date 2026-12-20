# Settings > Appearance > Time in Title for Modern's, Neo's and Dieter's status bars (make_modern_theme.py,
# make_neo_theme.py, make_dieter_theme.py): Off, the main menu (its title's icon, 33) has "iPod" in its clock's
# place, as a stock iPod's title with the setting off; On, its clock as before. Every other screen keeps its clock.
# GPL v2 or later, as the rest of themes/tools.

CLOCK = '%?cf<%cH:%cM|%cl:%cM>'
MENU_CLOCK = '%?if(%Li, =, 33)<%?St(time in title)<' + CLOCK + '|iPod>|' + CLOCK + '>'


def menu_clock(sbs):
    """the status bar's skin with its clocks so"""
    assert CLOCK in sbs
    return sbs.replace(CLOCK, MENU_CLOCK)
