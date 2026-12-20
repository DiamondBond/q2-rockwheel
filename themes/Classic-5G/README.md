# Classic (5G)

Classic (5G) is one of RockWheel's themes, with Classic, Modern, Neo and
Dieter. It is chosen under Settings > Appearance > Theme.

These skins run only on RockWheel's firmware: they use skin tags, theme
metrics and settings that stock Rockbox doesn't have.

## What it looks like

An iPod 5G with Apple's firmware 1.3, as close as RockWheel's screens allow:

- The title bar: a light grey gradient and a dark line under it, the play or
  pause sign at the left with the lock beside it, the battery at the right,
  the list's name in the middle. The main menu's title is "iPod".
- Lists in RockWheel Sans Bold, nine rows of 24 px under the bar, with no
  pane beside the menus. The selected row is the stock blue bar, its gradient
  dithered as on a stock 5G. A chevron on every row that leads further.
  Sections' names on a grey bar. Rows of two lines, as albums with their
  year and artist, are 36 px, six on the screen, with the cover at the left.
- The scrollbar is the stock one, its thumb's rows lighter and darker in
  turn. Quick Scroll's letter stands in a dark box with rounded corners, as
  stock's. A hint stands at the foot of the list, across the screen under a
  thin rule, in blue Inter Regular.
- Now Playing: "3 of 10" over a flat cover of 100 px, the title, artist and
  album beside it, the stock progress bar and the times under them. A long
  title scrolls at stock's pace after five seconds; the artist and album are
  cut short. Without a cover the lines start at the left. The shuffle and
  repeat signs stand at the top right, Repeat One's with its "1". As the
  volume changes, its bar stands between the two speakers, a lock in place of
  the loud one at the Volume Limit. Select goes through stock 1.3's views:
  the scrubber's diamond on the empty track, the cover at 200 px in its grey
  frame, the lyrics under the song's name with the stock scrollbar beside
  them, and the rating's five stars, a glass bead for each one not given. A
  podcast's or an audiobook's speed comes after the scrubber, as does a
  song's with Pitch in Now Playing, its bar between a tortoise and a hare;
  a podcast's or a book's scrubber shows beside the times what Previous and
  Next do.
- About is a list, as stock's: the iPod's name, its songs, photos, capacity,
  free space, version, serial number, model and format.
- The USB screen, the charging screen and Charge Only are drawn as a stock
  5G's: the "Do not disconnect" sign and the large battery.
- Cover Flow moves as a stock iPod's: the covers stand at their places and
  turn to the walls with the same easing over one second, four clicks of the
  wheel a cover, under the same title bar.
- Settings > Brightness is a stock 5G's: no text, only Now Playing's blue
  bar across the middle between a small sun and a large one.
- The radio shows iClassic Square's LCD, the frequency large over the dial, under
  the title bar, with the radio's sign at its left while it plays.

## Settings

- **Colour** (Settings > Appearance > Theme): the selected row, the play and
  pause signs, Now Playing's bars and the scrubber's diamond, and
  Brightness's bar take the colour, as in Classic.
- **Cover Colours** puts Now Playing in the cover's colours, each of the
  views Select goes through as well.
- **Dark Theme** shows its dark look, made as iClassic Square's dark one is: the
  lists in Classic Dark's colours on its near-black ground, the title bar in
  dark greys with its signs light and the battery's and the play sign's
  colours kept, and Now Playing, its views, Brightness, Cover Flow and the
  USB, charging and car screens on the same ground. The selected row, the
  scrollbar's thumb and the progress bar's blue stay as in the light look,
  as in Classic Dark; the hints are a lighter blue. Night Mode's hours show
  it too.
- **Battery Percentage** shows the level left of the battery; Night Mode's
  moon stands left of that.
- **Now Playing Rating** (Always, or Only Rated for a rated song) puts five
  small stars under the album, the lines closer together beside the cover.
- With **Half-Star Ratings** the wheel sets the rating by half stars; a half
  star given on the Mac shows either way. **Volume Number** shows the volume
  under its bar, where the times are.
- Moving Cover and Angled Cover are not in the list: there is no pane, and
  the cover never turns.

## On the iPod photo

The photo's 220x176 screen has skins of its own, in `220x176/.rockbox`. The
title bar, its signs and Now Playing's progress bar are the Video's, not
scaled, as iClassic Square's are there; the shuffle and repeat signs are
iClassic Square's smaller ones. The radio's LCD is iClassic Square's there,
under the taller title bar.
Select in Now Playing goes through the Video's views, in the same order and
with the same speakers, tortoise, hare, diamond and stars: the cover at
140 px, and the lyrics in Inter SemiBold 15 under the song's name in Bold 14.
The lists are in RockWheel Sans Bold 14, eight rows of 19 px; rows of two
lines are 38 px. Now Playing's cover is 70 px. RockWheel Sans has no smaller
sizes and no Regular of that size yet, so the second lines, the hints and an
album's artist and counts take Inter there, and its songs' numbers and
lengths Bold. The USB and charging screens are the ones Classic had before
it took Classic (7G)'s look, and Cover Flow
moves as in the other themes. Cover Beside Menu is not in the list, as there
is no pane.

## How it is built

Nothing under `.rockbox/` or `220x176/.rockbox/` is edited by hand. One
script writes all of it:

    python3 themes/tools/make_classic5g_theme.py

It writes, for each screen, `Classic-5G.sbs` (the title bar over every list),
`Classic-5G.wps` (Now Playing) and `Classic-5G.fms` (the radio), their
pictures in `wps/Classic-5G/` and `backdrops/Classic5G_bd.bmp`; and the dark
look's `Classic-5G-Dark.sbs`, `.wps` and `.fms`, made from those by Classic
Dark's rule (the radio's LCD from Classic Dark's)
(`make_dark_theme.py`'s tables and tones), their pictures in
`wps/Classic-5G-Dark/` and `backdrops/Classic5G_bd_dark.bmp`. It also writes
three headers the firmware draws from: `apps/gui/classic5g_glyphs.h`, the
chevron, `apps/gui/classic5g_power_art.h`, the pictures of the USB and
charging screens and of Cover Flow's title bar in either look, and
`apps/gui/classic5g_brightness_art.h`, Settings > Brightness's bar and suns
in either look.
The car's and Updating Library's screens take their battery's and bar's
tones from `apps/gui/car_signs.h`, which `make_car_signs.py` writes.
Rebuild the firmware after they change. The pictures are drawn by
`classic5g_art.py` from polygons and smooth masks, their tones measured on a
stock 5G's screen and written there as numbers (the title bar's gradient as
its tones and the pattern that mixes them); no picture is copied from
Apple's. The places of the bar, the rows and Now Playing were measured on
the same screen. Some pictures are taken from iClassic Square's folder
instead: the shuffle and repeat signs, set in stock's near-black; in
`view_pictures()`, the views' two speakers, lock, tortoise, hare, Normal's
mark and hints; and the radio's backdrop under this title bar, its volume
bar, speakers and sign (see the credits below).

The fonts are RockWheel Sans, made by `make_rockwheel_sans.sh`, and the hints'
21-Inter-Regular, made by the same script; the lyrics are in Inter's
19-Inter-SemiBold, on the iPod photo 15-Inter-SemiBold. See `../README.md`.

## What it depends on in the firmware

Its entry in `ui_themes[]` (`apps/gui/ui_theme.c`), with a light and a dark
look whose scrollbars are tables of columns (`scrollbar_steps`), and these
metrics (`apps/gui/ui_theme.h`): `UI_METRIC_SCROLLBAR_RIPPLE`,
`UI_METRIC_SELECTION_DITHER`, `UI_METRIC_INITIAL_WIDTH`, `_RADIUS` and
`_FLAT` (Quick Scroll's box), `UI_METRIC_HINT_RULE` 2 and
`UI_METRIC_HINT_WIDE`, `UI_METRIC_ROW_TEXT_DY`, `UI_METRIC_NO_PANE`,
`UI_METRIC_HEADER_ONE_LINE`, `UI_METRIC_VALUES_WITH_NAME`,
`UI_METRIC_ABOUT_LIST`, `UI_METRIC_POWER_5G` (the USB and charging screens,
`apps/gui/classic5g_power.c`), `UI_METRIC_COVERFLOW_STOCK` (Cover Flow
opening with the doors from a list beside the pane, `apps/root_menu.c` and
`apps/gui/transition.c`), `UI_METRIC_BRIGHTNESS_5G` (Settings > Brightness,
`apps/gui/brightness_strip.c`), `UI_METRIC_LYRICS_PITCH` (the lyrics' 20 px
lines, `apps/gui/lyrics.c`) and `UI_METRIC_NP_ORDER_5G` (the order of Now
Playing's views, `apps/gui/wps.c`, which also draws the lyrics' scrollbar in
the skin's `lyricsbar` viewport). On the iPod photo the first four of the
last five are 0, its lyrics' lines at their font's height.
`UI_METRIC_NP_MARQUEE` gives Now Playing's scrolling title stock's pace
(`apps/gui/skin_engine/skin_render.c`, `lcd_scroll_set_pace()`), on either
screen. Its
row of glyphs in `apps/gui/line.c` takes the chevron from
`classic5g_glyphs.h`. The setting's value in config.cfg is
`ui theme: classic 5g`.

## Author, credits and licence

Designed by Sergei Sarkisian for RockWheel. The skins, images and glyphs are
licensed under Creative Commons Attribution-ShareAlike 3.0, or, at your
choice, under the GNU General Public License, version 2 or later, as the
other themes' are; the scripts are code, under the GPL.

- The shuffle and repeat signs in Now Playing are iClassic Square's
  (`../iClassic-Square`, by Humberto Santana), on the iPod photo the same
  signs redrawn at 85 % by `make_classic_modes.py`, inked in stock's
  near-black or in the dark look's ink. The speakers beside the volume's bar
  are iClassic Square's originals too, set on white. The lock, the tortoise, the
  hare, Normal's mark and a podcast's hints were drawn for RockWheel in
  iClassic Square's folder and are taken from there; the tortoise, the hare
  and Normal's mark are retoned to the speakers' grey; the dark look's
  copies of them are retoned for the dark ground. The radio's pictures, its
  LCD, its volume bar and speakers and its sign, were drawn for RockWheel by
  `make_radio_art.py` in iClassic Square's folders, light and dark, and are
  taken from there. All of these are under Creative Commons
  Attribution-ShareAlike 3.0 alone, as iClassic Square is.
- Cover Flow's motion follows the description of the stock firmware's Cover
  Flow made for AstraPod: the covers' places, the easing, the timing and the
  reflection.
- The fonts are under the SIL Open Font License 1.1: see `../README.md` and
  `RockWheel-Sans-OFL.txt`.
