# Dieter

Dieter is one of RockWheel's four themes, with Classic, Modern and Neo. It is
chosen under Settings > Appearance > Theme.

These skins run only on RockWheel's firmware: they use skin tags, theme
metrics and settings that stock Rockbox doesn't have.

## What it looks like

Quiet and precise, with a little depth:

- Warm whites and light greys with near-black type; the dark version is the
  black of a device's body. The ground is lit from the top. Nothing is in
  colour but the cover and one small signal: the selected row's name,
  settings' values, Now Playing's needle, Search's caret and chosen key, Cover Flow's
  chosen track and the rating's lit lamps.
- One margin of 16 px (14 on the iPod photo) for the names, the covers and
  the scale; the status line's clock and glyphs 4 px from the screen's sides,
  where the menu's text starts.
- Rows of 27 px in Inter SemiBold, 36 for two lines. The selected row is a
  flat band the list's width, its top row lit (right under the status line
  the hairline instead) and its foot shaded, its name in the signal colour.
  A chevron on the selected row, and
  on the main menu's Now Playing row while it is selected, as in Classic. A
  group's name is small and grey, low in its row, a hairline under it. On and
  Off are words.
- A status line on its own strip with a hairline under it, a list's first
  row right under the hairline (on 220x176 a lit lip under the hairline, the
  list's first row over both).
- The main menu's pane is a recess, which shows by the row selected, as
  Classic's: beside Music the albums' pictures one after another,
  panning and fading into each other, its wall's shadow over their first
  columns; beside Extras a clock with a printed scale and the date; beside
  Shuffle Songs the shuffle sign in ink with the iPod's name and the number
  of songs; beside Settings the disk's use as a ring in a printed scale of
  ticks; beside Photos the photos the same way as Music's pictures, or with
  none to come the grille and their count; beside the others the song playing, its
  cover of 111 px under glass in a recess with Now Playing's lips, its title,
  artist and album under it, or without a cover a speaker's grille punched
  in the floor; with nothing playing the grille and the library's count.
- Now Playing: a square cover with a shadow of a pixel; the title, artist,
  album and place beside it as one block; the progress as a tuning scale
  behind glass, the played part in ink and a needle in the signal colour,
  grey while paused, with a knob while scrubbing. The volume shows in the same
  window, "Volume" printed under it and the level at the right. The rating
  view is five push keys, their lamps lit for the stars set; the small rating
  line is five small lamps. A half star's lamp is lit, and now and then, at a
  random 20 to 60 s, goes out and flickers as with a loose contact: Quake's
  "fluorescent flicker" at its 100 ms a letter, each change through a dim
  frame of 40 ms. The firmware steps it (`%rl`, apps/gui/skin_engine/rating_lamp.c)
  and puts only the lamp's box on the screen for each step. Without a cover,
  its place is recessed with the grille.
- Quick Scroll's letter is cut into a light round key; Search's letters are
  typewriter keys, the one chosen ringed in the signal colour.

## Settings

- **Colour** (Settings > Appearance > Theme): the signal colour, Orange (the
  default), Red, Yellow (a mustard in the light version) or Green.
- **Dark Theme**: the dark version; it changes while music plays.
- **Rating** and **Format and Bitrate** (Appearance > Now Playing), as in the
  other themes. Dieter has no Cover Colours and no Angled Cover: the cover is
  the only large colour, and it never turns.

## On the iPod photo

The same rules on 220x176: a margin of 14, a status line of 16 rows, rows of
20 px in Inter SemiBold of 12 px, two-line rows of 32 with covers of 32 px;
Now Playing's cover 96 px. The pane is beside the main menu alone, 110 px
from column 110: beside Settings and Photos as on the Video, beside the
others the music, the cover filling the pane, or the grille.

## How it is built

Nothing under `.rockbox/` is edited by hand. This script writes all of it
but the pane's few pictures below:

    python3 themes/tools/make_dieter_theme.py

It writes, for each screen and look, `Dieter.sbs` and `Dieter.wps`
(`Dieter-Dark.*`), every picture in `wps/Dieter/` and `wps/Dieter-Dark/`, the
backdrops (`backdrops/Dieter.bmp`, with the main menu's pane, and
`wps/<look>/Wide.bmp` for the screens of the whole width), and
`apps/gui/dieter_glyphs.h`: the list marks, the missing covers' tiles, the
dial's ticks, Search's keys and the USB screen's sign, which the firmware
draws itself. The pictures of the Video's pane's Extras, Shuffle Songs and
song playing (`Clock Face.bmp`, `Shuffle Pane.bmp`, `Pane Cover Right.bmp`,
`Pane Cover Foot.bmp`) are made after it by `make_pane_art.py`, which needs
numpy and Pillow and reads this script's `Cover Right.bmp` and `Cover
Foot.bmp`; the skins take their places from it. Every picture is made as
the screen shows it, each pixel an RGB565 colour, the gradients dithered at
their places on the screen by the table `tools/buildzip.pl` dithers a
backdrop with. The colours are in `LOOKS` at the script's top and must
match Dieter's entry in `apps/gui/ui_theme.c`. Rebuild the firmware after
the header changes.

A light and a dark skin load the same fonts and pictures of the same sizes,
so that Dark Theme reloads them while music plays.

## What it depends on in the firmware

Its entry in `ui_themes[]` (`apps/gui/ui_theme.c`), and these metrics and
roles (`apps/gui/ui_theme.h`): `UI_METRIC_SELECTION_DOT` and
`UI_COLOUR_SIGNAL` (the cursor, the episodes' rings in its column), the
look's `bevel[]` (the band's lit top and shaded foot),
`UI_METRIC_GROUP_HAIRLINE`, `UI_METRIC_SCROLLBAR_THUMB_W`,
`UI_METRIC_PANE_SHADE`, `UI_METRIC_RING_TICKS`, `UI_METRIC_SEARCH_KEYS`,
`UI_METRIC_SPLASH_HIGHLIGHT`; Quick Scroll's key is the status bar skin's
picture labelled `qskey` (`skin_image()`). Its skins use `%nv(1)`, the
volume's level alone, `%xS(label)`, a picture drawn as a mask in the
signal colour, and `%rl`, a half star's lamp as it flickers (1 lit, 2 dim,
3 out), besides the tags Neo's README lists. The setting is `dieter colour`.

## Author and licence

Designed by Sergei Sarkisian for RockWheel, from scratch. The skins, images
and glyphs are licensed under Creative Commons Attribution-ShareAlike 3.0, or,
at your choice, under the GNU General Public License, version 2 or later, as
the other themes' are; the script is code, under the GPL. The fonts are under
the SIL Open Font License 1.1: see `../README.md`.
