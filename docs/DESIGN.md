# Designing a FreeBSD-X app

How a FreeBSD-X screen should look, and the values to build it from. It is
for anyone writing an app or a part of the shell. [`GUIDE.md`](GUIDE.md)
covers how to build an app; this covers how it should look.

Some of what follows exists today and some is planned: each section says
which. Until the planned parts land, use the values given here by hand, so
that moving to the named versions later changes nothing on screen.

## The idea

Every app should look as if one person drew the whole system. That comes from
choosing from a short list, never from a free hand:

- a colour is named for what it does ("secondary text", "danger"), not typed
  as numbers;
- a space, a corner and a text size each come from a fixed scale of a few
  steps;
- the same thing (a main button, an empty list, a focused field) looks the
  same everywhere.

Today the apps and the shell type in 106 different colours, 10 text sizes and
6 corner radii. That is why buttons, badges and empty states differ from app
to app. Every number below exists to replace a typed one.

## Colour

Colours come from the theme and follow dark mode and the accent the user
picks in Settings. Each role below is a field of `Theme` (`xkit/theme.h`):

```cpp
label->setColor(ThemeRole::TextSecondary);
row->setBackgroundColor(ThemeRole::AccentSubtle);
panel->setBackgroundColor(ThemeRole::Background, 0.96f);   // see-through
```

Given by role, a colour is looked up each time it paints, so it follows the
user switching dark mode or the accent, and the accent the app learns from the
desktop just after it has built its screen. (That arrives late: a colour
*copied* from the theme while building is the default, Blue, for good.)

To read a role's colour for your own drawing,
`ThemeManager::getInstance().colorOf(ThemeRole::Accent)`, at the time you
draw. UI drawn dark in both modes (the shell) calls
`ThemeManager::getInstance().keepDark()` once at start: its roles then come
from the dark theme whatever the mode, while the accent still follows.
`rgb(0x0060DF)` turns a hex code into a `Color`, for the theme's own tables; an
app shouldn't need it.

| Role | What it's for | Dark | Light |
|---|---|---|---|
| `background` | the window behind everything | `#161A24` | `#F2F2F2` |
| `surface` | cards, lists, fields | `#232838` | `#FFFFFF` |
| `surfaceRaised` | menus, pop-ups, dialogs (with a shadow) | `#2C3244` | `#FFFFFF` |
| `border` | separators, field outlines | white at 10% | black at 12% |
| `text` | body text, titles | `#E6E6E6` | `#1A1A1A` |
| `textSecondary` | captions, hints, disabled labels | `#9A9AA6` | `#5C5C66` |
| `accent` | selection, links, focus, toggles | the user's accent | the user's accent |
| `accentFill` | the main button's background | the accent, deepened | the accent, deepened |
| `onAccent` | text and icons on `accentFill` | `#FFFFFF` | `#FFFFFF` |
| `success` | done, connected, charging | `#4CD97F` | `#177A3A` |
| `warning` | needs attention soon | `#F2B833` | `#8A6100` |
| `danger` | errors, deleting, battery low | `#EB7A7A` | `#C62828` |
| `dangerFill` | a destructive button's fill (Remove, Kill, Log Out) | `#9E3030` | `#C62828` |
| `onDanger` | text and icons on `dangerFill` | `#FFFFFF` | `#FFFFFF` |
| `accentText` | the accent as text: a link, today's date, a highlighted value | Blue's `#409FFF` | Blue's `#086BCF` |
| `accentSubtle` | a selected row or day, with `text` on it (not `accentText`: 3.5:1) | Blue's `#1B4578` | Blue's `#D8EBFF` |
| `hover` | laid over a control under the pointer; a quiet button's fill | white at 8% | black at 6% |
| `pressed` | laid over a control held down, or a chosen one (a tab, an emoji) | white at 14% | black at 10% |

The dark theme is navy rather than neutral grey: it is FreeBSD-X's own look,
the shell's panels and the window behind every app were navy already, and
neutral grey cards sat oddly on them. `withAlpha(role, 0.96f)` makes a role
see-through, for panels over the desktop. Given as a background, `setBackgroundColor(ThemeRole::Hover)`,
a see-through role keeps its own faintness (the alpha given multiplies it);
`kTransparent` is no colour at all.

The three status colours are the ones the shell already types in most often
(green 0.35/0.85/0.45, amber 0.95/0.72/0.20, red 0.85/0.35/0.35), made to
read on both themes.

**Contrast.** Body text needs 4.5:1 against what's behind it; large text
(18 px, or 14 px bold) and icons need 3:1. The table's pairs pass:
`text` on `surface` is 11.8:1 in dark, `textSecondary` on `surfaceRaised`
(the closest) 4.6:1.
The accents don't pass on their own: white on Blue (`#0A84FF`) is 3.65:1 and
on Purple 3.5:1. That's why `accentFill` exists: Blue deepened to `#0060DF`
carries white at 5.6:1. Orange is light, so its `onAccent` is near-black
(`#1A1A1A`, 8.5:1). `tests/unit/theme_test.cc` checks every text role on
every surface, in both themes and with each accent; the `contrast` e2e
scenario checks what's on screen.

**Don't:**
- type a colour into an app. If no role fits, the role is missing: add it
  to the theme rather than to the app;
- show state by colour alone: a red field also says what's wrong;
- use the accent for anything that isn't interactive or selected, nor for a
  category (a file type, a protocol, a chart's series): those keep their own
  colours, or they'd all turn the user's accent.

**Around pictures, films and pages** the colours don't follow the theme: a
photograph looks the same on a light desktop and a dark one, and so does
what's behind it. `media::stage` is behind it, `media::bar` a bar or panel
beside or over it, `media::scrim` the dark laid over it under a note, and
`media::onMedia` / `media::onMediaDim` the text and signs on those. Image
Viewer, PDF Viewer and Video Player take them; a new viewer does too.

## Space

**Use a 4-pixel grid:** 4, 8, 12, 16, 24, 32. Most of the code already
does (paddings of 4, 8 and 12 are the commonest). The odd ones out (6, 10,
14) should move to the nearest step.

| Step | Use |
|---|---|
| 4 | between an icon and its label |
| 8 | between controls in a row; inside a compact button |
| 12 | inside a card or a list row |
| 16 | between groups; a window's inner margin |
| 24 | between sections |
| 32 | around a page's main content, an empty state |

In code: `space::xs` (4), `space::s`, `space::m`, `space::l`, `space::xl` up to `space::xxl` (32).

## Corners

Three radii:

| Radius | Use |
|---|---|
| 6 | controls: buttons, fields, toggles, chips |
| 12 | cards, pop-ups, menus, panels (a `RenderBox` with a background rounds at 12 already) |
| half the height | pills: badges, the volume and brightness pop-up, tags |

In code: `radius::control` (6), `radius::card` (12), `radius::pill(height)`, and
`radius::inside(outer, gap)` for one inside another.

A rounded thing inside another keeps the outer radius minus the gap, or it
looks pinched; a card at 12 with 4 of padding holds controls at 8 at most.

## Text

DejaVu Sans is the system face. Six sizes for reading and two for show, with weight carrying the rest of
the hierarchy: `TextWidget::setFontWeight` (exists today) with 400 or 700.
DejaVu has no weights between, so a 500 or 600 lands on one of the two.

| Style | Size | Weight | Use |
|---|---|---|---|
| caption | 11 | 400 | timestamps, footnotes, badges |
| body | 13 | 400 | almost everything |
| bodyStrong | 13 | 700 | list row titles, labels that lead |
| subtitle | 15 | 700 | group headings, dialog titles |
| title | 18 | 700 | a page's heading |
| largeTitle | 24 | 700 | one per screen at most: a clock, a welcome |
| display | 30 | 400 | a page's one big line: a readout, a name, a first-run title |
| hero | 48 | 400 | one big number or sign with room around it: a temperature, an alarm's time |

Today the most common size is 11; body text moves to 13. Small text is the
first thing a high-resolution screen makes unreadable, and the ZenBook's
13-inch 1080p panel is exactly that screen. Sizes are in points that follow
the display scale; never shrink text to make it fit, let it wrap or elide.

In code: `TextWidget("Hi", TextRole::Body)`, `setTextRole(TextRole::Subtitle)` (size and weight),
or `textSize(TextRole::Caption)` where only a size is taken.

## Icons

FreeBSD-X has its own icons: 168 one-colour symbols, each a line of
coordinates in `sdk/xrender/icons/icons.txt`, built into a font that's part
of every program. In code an icon is a name in a string
(`ICON_BELL " Alerts"`, from `shared/icons.h`), drawn like text: in the
text's colour, at the text's size, on any theme. They aren't copied from
anyone's set, and none may be: draw new ones here.

**Weight.** An icon is as heavy as the text it's in. There are four weights,
and the renderer picks one from the text's own:

| Text | Icon's line (of a 24-unit grid) |
|---|---|
| Light (300 and under) | 1.2 |
| Regular, Medium | 2.0 |
| Semibold (600) | 2.4 |
| Bold (700 and up) | 2.9 |

So a bold heading's icon is bold with nothing asked for. Don't put a regular
icon beside bold text by giving it a label of its own.

A heavier line can close an icon's holes (a document's lines, the rain under
a cloud). The builder checks each icon at each weight against how it was
drawn, and gives one that would lose a hole, or have two parts join, the
heaviest line that keeps them. `icon_font --weight=2.9 --kept icons.txt`
lists what each ended with.

**Place.** An icon's middle is on the middle of the text's capitals, whatever
the font: write the icon and the label in one string, with a space between,
and they line up. Don't nudge an icon by hand.

**Size.** An icon's box is 1.2 times the text's size. Use the text sizes:
13 in lists and buttons, 16 in the taskbar and toolbars, 22 and up for an
empty state's picture. Full-colour pictures (app icons, 32 and up) are
image files, not these.

**Colour.** Most icons are one colour, the text's. Some are in layers, each
in a colour of the theme: Files' folders, documents, home, trash, snapshots
and drives (`folder-color` and the others). In `icons.txt`, `~accent`
before some steps puts them in a layer of that colour; the layers are drawn
in order, each over those before. The colours are the theme's roles
(`accent`, `accent-text`, `accent-fill`, `accent-subtle`, `secondary`,
`soft` for the text's own colour fainter, `success`, `warning`, `danger`),
so a coloured icon follows dark and light and the accent: orange folders
with the orange accent. Use colour for what a thing *is* (a folder, a
drive); keep icons of actions (close, delete, share) in the text's colour.
The font carries the layers as OpenType COLR and CPAL tables.

**Values.** Wi-Fi, volume and battery show how much: `iconAt(ICON_WIFI, 0.6)`
(0 to 1) gives the icon with its parts lit up to there and the rest drawn
faint, as Apple's variable symbols do. In `icons.txt`, `@0.5` before the
steps that light up at 0.5; each level is a glyph of its own, so it's drawn
like any other icon. Use it for a level that changes; don't spell the level
out in signs (▁▃▅).

**Drawing one.** On the 24 x 24 grid, keep 2 units clear at the edges; lines
(`p`, `c`, `a`, `r`) for the shape, fills (`F`, `d`, `R`) only for small
solid parts; leave 2.4 units between lines that mustn't join, so that the
bold has room. Add it at the end of `icons.txt` (an icon's number is its
place), then `icon_font --header`. The test `xrender icons` checks every
icon in every weight.

An icon-only button has an accessible name (the screen reader says it) and a
tooltip. Where the meaning matters and there's room, add the word.

## Components

The same thing looks the same everywhere. When an app needs one of these,
use the shared one; when it needs something new, it belongs here first.

- **Buttons.** One *main* button per view at most (`accentFill`, `onAccent`
  text), for the action that moves the user forward: Save, Allow, Send.
  Others are *secondary* (`surface`, a `border`, `text`). A destructive
  action (Remove, Kill, Log Out) is `dangerFill` with `onDanger` text, and asks
  first unless it can be undone. Height 28, radius 6, 12 on each side.
- **Lists and Settings.** Rows grouped in a rounded `surface` card, 12 inside,
  a `border` line between rows, the label on the left and its control on the
  right. A group has a `subtitle` heading above the card, not inside it.
- **Fields.** `surface`, a `border` that becomes `accent` when focused, a
  `textSecondary` placeholder. An error says what to do, under the field,
  in `danger`.
- **Empty states.** Centred: a 32-pixel icon in `textSecondary`, one line
  saying what would be here (`subtitle`), one saying how to add it (`body`,
  `textSecondary`), and the button that does it, if there is one.
- **Pop-ups and menus.** `surfaceRaised`, radius 12, a soft shadow, sized to
  their content: never a full-screen box with something in the middle (the
  volume pop-up was one until xshell 8bb1d08).
- **Read-only text that can be copied.** A multi-line field with
  `setReadOnly(true)` (xkit 62a4a98), not a stack of labels.

## Focus and the keyboard

Everything that can be clicked can be reached with Tab and worked with the
keyboard. xkit draws the focus ring on the element Tab moved to (exists
today); don't hide it, and don't draw one of your own. Return activates the
main button, Escape closes a pop-up or dialog. The `shell-keyboard` and
`layout-audit` scenarios check the shell.

## Motion

Motion explains a change, it isn't decoration. 150 ms for a control
(a toggle, a hover), 250 ms for something that arrives (a panel, a pop-up),
ease-out on the way in. Nothing moves when the user turns on Reduce Motion:
`xkit/animation.h` already jumps to the end then, so use it rather than
timing things by hand.

## Depth and translucency

Depth comes from the surface roles and a soft shadow on `surfaceRaised`, not
from borders everywhere. Translucent, blurred sidebars and panels (as on macOS
and Windows 11) are **planned as an option**: they are drawn on the graphics
chip, and where there is none (this desktop draws in software on an older
iMac) they would cost every frame. The design must read the same without them.

## Checking your screen

- `scripts/headless-e2e.py layout-audit contrast` on the shell; add your app
  to them.
- Look at it in dark and in light, with each of the three accents, at 100%
  and 200% scale, and with the screen reader on.
- No typed colour, text size or radius in your diff that isn't in the
  tables above.
