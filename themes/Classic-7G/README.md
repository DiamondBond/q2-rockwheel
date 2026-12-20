# Classic

Classic is the theme RockWheel starts with, one of its themes with Classic
(5G), Modern, Neo and Dieter. It is chosen under Settings > Appearance >
Theme. Settings called it Classic (7G) until it took the place of the
Classic that was iClassic Square (`../iClassic-Square`), which is no longer
installed. Its folder, its files and scripts, and the firmware's code for it
keep the name Classic (7G) had: `Classic-7G`, `classic7g_*`.

These skins run only on RockWheel's firmware: they use skin tags, theme
metrics and settings that stock Rockbox doesn't have.

## What it looks like

An iPod classic with Apple's firmware 2.0.5, as close as RockWheel's screens
allow, in Inter, iClassic Square's fonts:

- The title bar: 20 rows of a light grey gradient over a dark line, the
  screen's name at the left, the play or pause sign and the battery at the
  right, the lock and Night Mode's moon beside them. The main menu's title is
  "iPod".
- Lists in Inter Bold under the bar, their rows as stock's: a list's 220 px
  as nine rows, the first four 25 px and the others 24. The selected row is
  the stock blue bar between a light line and a dark one. Rows of two lines, as
  albums with their artist, are 36 px, with the cover at the left and a thin
  rule under each, the second line in the stock grey. A chevron on the rows
  of a menu that lead further. A setting's value stands beside its name in
  the stock blue. The scrollbar is the stock thin thumb with no track, which
  shows as the list moves and fades soon after. A setting's hint shows under
  the rows on the slate of stock's Settings pane, in white, each line centred.
- The main menu has a pane beside it, as stock's, which shows by the row
  selected:
  - Music: the albums' pictures one after another, each panning slowly
    behind the pane; with none, the note and the count of songs;
  - Photos: the photos one after another, as Music's pictures, black while
    one is read; with none to come the icon and their count, or the icon
    and "No Photos";
  - Extras: a map with a clock face whose hands show the time, and the date;
  - Radio: the radio's icon, its sign and the frequency under it;
  - Settings: the iPod's name, the logo, the disk's bar and its free space;
  - Shuffle Songs: its icon and the count of songs;
  - while music plays, on the other rows: the cover over its shadow, the
    song, the artist and the album.
  Music's own menu has the same pane, and Photos' own menu its photos the
  same way, an album's own from its first.
- Going into a list from beside the pane, the list slides in over the pane
  and the menu moves aside, as stock's. Cover Flow opens from Music as
  stock's: the menu leaves to the left and the pane to the right, with the
  covers between them, then their names and its own title bar come. Menu
  brings the pane and the menu back over the covers. Its covers move as a
  stock iPod's.
- Now Playing: the cover turned as stock's, its reflection fading down to the
  screen's foot, the title, artist, album and "3 of 10" beside it, the
  progress bar with its own reflection and the times under them. An explicit
  song has its E after the title. Select goes through the stock views: the
  scrubber, the rating and, when the song has them, the lyrics.
- The radio's screen is a stock iPod classic's: the title bar and the ground
  of Brightness and About, the frequency in large white digits with their
  reflection, and on the dark band at the foot the dial with its orange
  needle while tuning and 3 seconds after, or the volume between its speakers
  while it changes; Select shows the station's name and text there.
- The USB screen: the orange disc with the dock connector. While the
  computer copies, the two sync arrows turn on it instead. After an eject with
  the cable still in, "OK to Disconnect" with the stock bar, which fills as the
  iPod updates its library; then the main menu. The car's screen and Updating
  Library have the same bar.

## Settings

- **Time in Title** (Settings > Appearance; Off at first): in this theme, as
  in Classic (5G), the title bar shows the time a moment after a screen
  comes, and the name again as the wheel turns, as stock's. In the other
  themes it only switches the main menu's clock.
- **Scrollbar** (Settings > Appearance): in this theme one row of three
  values: **7G**, the stock thin thumb that fades (the first value); **5G**,
  a bar that stays, iClassic Square's; **Off**, shared with the other themes.
- **Angled Cover** turns Now Playing's cover as stock's; this theme has its own,
  on at first.
- **Battery Percentage** shows the level left of the battery.
- **Dark Theme** shows its dark version, which stock doesn't have, made as
  Classic Dark is: the title bar a dark grey with its glyphs light, the lists
  light on #121214 with stock's blue selection, Now Playing and Cover Flow on
  the dark ground, the radio's ground dimmed. The main menu's pane and
  the USB screens are the same in both, as they are dark already.
- **Colour**, with its colours (Blue, stock's, at first): the selection with
  its two lines, a setting's value and Now Playing's pictures in blue (its
  bar, the scrubber's knob, the stars, the play sign) take the colour
  chosen, and Multicolor gives Music, Podcasts and Audiobooks their own, as
  in Classic (5G). Each of the theme's blues takes the colour's hue and
  saturation by Classic (5G)'s rule, at its own light times the colour's
  lightness in Classic (5G), so the selection keeps stock's light top over
  its deep foot; a value on the light ground reads 3 to 1 at least
  (`apps/gui/ui_theme.c`, `accent_own`). Moving Cover is not in the list:
  the pane's cover stands still as stock's.

## On the iPod photo

On the iPod photo's 220x176 screen Classic has its own skins and pictures,
in `220x176/.rockbox`, which `tools/buildzip.pl` installs there. They are
this theme laid out by the rules iClassic Square's photo version follows,
the Video's measures at 11/15:

- The title bar has 16 rows: 15 of the Video's gradient rows, taken evenly,
  over its line. Its signs, the battery and the lock are the Video's at
  their size; the name is in Inter Bold 14 and Battery Percentage in
  SemiBold 12. On a screen whose bar is beside the pane, the level takes the
  play sign's place, as in iClassic Square's.
- Lists in Inter Bold 17, as iClassic Square's there, in rows of 20 px,
  eight of them under the bar; rows of two lines 32 px, the second line in
  Medium 14. The chevron, a setting's value (Medium 14), the thumb of 3 px
  that fades and the hints in SemiBold 14 on the Settings pane's slate keep
  their places in the row at 11/15.
- The main menu's pane is 110 px from column 110. Its pictures are the
  Video's at 11/15, as iClassic Square's are there
  (`make_pane_art_220x176.py`), the Extras clock's numerals drawn again at
  this size and the hands where the firmware puts them on this screen.
- Now Playing is iClassic Square's there with this theme's title bar and
  bar: the cover of 96 px turned as the Video's, its reflection, the title,
  artist, album and count beside it, and the bar under them; the views
  slide as the Video's. Cover Flow is Classic (5G)'s there, stock's motion
  under the skin's title bar.
- Brightness, Volume Limit and About are those Classic had there before it
  took this look, as their stock screens are drawn for the Video's rows.
  The USB screens are as on the Video, at this screen's size: the disc, on
  which the sync arrows turn while the computer copies, and "OK to
  Disconnect" with the stock bar after an eject with the cable still in.
  The photo has no tuner, so no radio; the set still has its `.fms`, as
  iClassic Square's and Classic (5G)'s photo sets have.

A config.cfg that names Classic (7G) (`ui theme: classic 7g`) opens Classic,
with the Colour it names, which applies at once even where Classic (7G) had
no Colour row before. One of the Classic that was iClassic Square opens this
theme in its Colour and Dark Theme. Its Angled Cover is this theme's own
setting (`angled cover 7g`), on at first, so the old choice does not carry
over, and Cover Flow's card is stock's. A firmware from before shows
iClassic Square for Classic.

## How it is built

Nothing under `.rockbox/` is edited by hand. One script writes all of it:

    python3 themes/tools/make_classic7g_theme.py [--natural-earth <folder>]

It writes `Classic-7G.sbs` (the title bar over every list and the main
menu's pane), `Classic-7G.wps` (Now Playing) and `Classic-7G.fms` (the
radio's screen), their pictures in `wps/Classic-7G/` and
`backdrops/Classic7G_bd.bmp`; and the dark version from them by Classic
Dark's rule (`make_dark_theme.py`): `Classic-7G-Dark.sbs`, `.wps` and `.fms`,
the pictures in `wps/Classic-7G-Dark/` and `backdrops/Classic7G_bd_dark.bmp`.
Then it writes the same for the iPod photo in `220x176/.rockbox`, from the
Video's pictures it has just made and iClassic Square's photo skins
(`../iClassic-Square/220x176`).
Its pictures of the ground under Now Playing's modes and stars are Classic
Dark's. It also writes five headers the firmware draws from:
`apps/gui/classic7g_glyphs.h`, the lists' chevron,
`apps/gui/classic7g_clock.h`, the Extras clock's hands,
`apps/gui/classic7g_bar_art.h`, Cover Flow's title bar in both looks,
`apps/gui/classic7g_settings_art.h`, the dark title bar and the ground of
Brightness and About, Brightness's box and About's band, and
`apps/gui/classic7g_hint_art.h`, the slate under the settings' hints and the
list's shadow over it. Rebuild the firmware after they change.

The pictures are drawn by `classic7g_art.py` (the title bar, its signs, the
bars), `classic7g_note.py`, `classic7g_photos.py`, `classic7g_radio.py`,
`classic7g_shuffle.py`, `classic7g_extras.py` and `classic7g_settings.py`
(the panes' icons, the radio's pictures, the clock, Brightness's and About's
screens), from shapes and gradients written there as
numbers. The places and the tones were measured on a stock iPod classic's
screens with firmware 2.0.5, the radio pane's partly on photos of one; no
picture is copied from Apple's. The firmware draws the USB screen's sync
arrows and its bar itself (`apps/gui/classic_power.c`), from the same
measures.

These pictures come from elsewhere:

- The Extras pane's map is drawn from Natural Earth's 1:110m land and lakes,
  which are in the public domain (https://www.naturalearthdata.com/). Give
  the folder holding `ne_110m_land.geojson` and `ne_110m_lakes.geojson` with
  `--natural-earth`. Without it the script keeps the `Extras.bmp` already
  made.
- The Settings pane's logo is the one of iClassic Square's About Backdrop
  (`../iClassic-Square`), moved onto this pane's ground, and so is About's,
  smaller, on About's ground; and the note Now Playing shows where a cover is
  missing is the one on the tile of iClassic Square's backdrop
  (`iClassic_bg.bmp`), Classic Dark's in the dark version. Where iClassic
  Square has other pictures there, as on a branch whose About Backdrop has
  a neutral picture rather than Apple's logo, run the script again on that
  branch so that this theme has the same ones: it writes
  `Settings Logo.bmp` and `Now Playing.bmp` in both `Classic-7G` and
  `Classic-7G-Dark` on either screen, `About Logo.bmp` in the Video's, and
  the skins, whose logo's place follows the logo's size.

The fonts are iClassic Square's Inter ones: 24-Inter-Bold for the lists,
Bold 17, 18 and 14 for the title bar, the times and Battery Percentage,
Medium and SemiBold for the second lines and the hints, and the radio's own
84-Inter-Digits and 35-Inter-Unit. See `../README.md`.

## What it depends on in the firmware

Its entry in `ui_themes[]` (`apps/gui/ui_theme.c`), its two looks
`CLASSIC7G_LOOK` and `CLASSIC7G_LOOK_DARK` (each look's skin, backdrop and
colours), with the flags
`own_angled_cover` and `cover_angle` (Now Playing's turn), `accent_own`
(Colour on its own blues, `accent_update()`), `pane_slideshow`
(the Music pane's pictures, `apps/gui/skin_engine/menu_slideshow.c`, with
their index built at Updating Library) and `split_slide` (the slide beside
the pane, `apps/gui/transition.c`), and these metrics
(`apps/gui/ui_theme.h`): `UI_METRIC_STATUS_ROWS`, `UI_METRIC_PANE_LEFT` and
`UI_METRIC_PANE_SHADOW`, `UI_METRIC_SCROLLBAR_CAPSULE` and
`UI_METRIC_SCROLLBAR_FADE` (the thumb, which lightens the dark look's
rows, `apps/gui/bitmap/list.c`), `UI_METRIC_ROW_RULE`,
`UI_METRIC_SELECTION_LINES`, `UI_METRIC_PANE_PLAIN_COVER`,
`UI_METRIC_EXPLICIT_BADGE`, `UI_METRIC_COVERFLOW_STOCK` (Cover Flow opening
with the doors from a list beside the pane, `apps/root_menu.c` and
`apps/gui/transition.c`), `UI_METRIC_RADIO_7G` (the radio's dial
and reflection, `apps/radio/radio_skin.c`), `UI_METRIC_ROW_SPREAD` (the rows
of 25 px, `apps/gui/bitmap/list.c`), `UI_METRIC_HINT_PANE` (the hints on the
pane, from `apps/gui/classic7g_hint_art.h`) and `UI_METRIC_NP_SLIDE`,
`UI_METRIC_NP_STRIP_TOP` and `UI_METRIC_NP_PAGE_TOP` (Now Playing's views
sliding as stock's, `apps/gui/transition.c`). The skins use RockWheel's tags
`%LK` (Time in Title), `%LS` (the pane by the row), `%tu` (the radio
tuned just now) and `%Cr` with its third value (the reflection's length).
The Extras clock's hands are drawn into the viewport labelled `paneclock`
(`apps/gui/skin_engine/pane_clock.c`). The USB screens take the theme by
`classic7g_power()` (`apps/gui/classic_power.c`). Its row of glyphs in
`apps/gui/line.c` takes the chevron from `classic7g_glyphs.h`. The settings'
values in config.cfg are `ui theme: classic` (and `classic 7g`, its name
before, read as it: `apps/settings.c` `cfg_was[]`), `scrollbar look: 7g` or
`5g`, and `angled cover 7g`.

## Author, credits and licence

Designed by Sergei Sarkisian for RockWheel. The skins, images and glyphs are
licensed under Creative Commons Attribution-ShareAlike 3.0, or, at your
choice, under the GNU General Public License, version 2 or later, as the
other themes' are; the scripts are code, under the GPL.

- Now Playing's skin started from iClassic Square's (`../iClassic-Square`,
  by Humberto Santana), and these of its pictures are iClassic Square's,
  copied by the script: the repeat and shuffle signs (Shuffle Songs' and
  Shuffle Albums'), the speakers and the lock beside the volume's bar, the
  scrubber's knob and hints, the stars and the ratings, the tortoise, the
  hare and Normal's mark; in the dark version, Classic Dark's of the same.
  They are under Creative Commons Attribution-ShareAlike 3.0 alone, as
  iClassic Square is.
- The note on Now Playing's tile where a cover is missing, and the Settings
  pane's and About's logo, are whichever iClassic Square's backdrops have,
  taken by the script (see above), under the licence of those pictures.
- Cover Flow's motion follows the description of the stock firmware's Cover
  Flow made for AstraPod: the covers' places, the easing, the timing and the
  reflection.
- The Extras map is from Natural Earth (public domain).
- The fonts are under the SIL Open Font License 1.1: see `../README.md`.
