<h1 align="center">nswiv</h1>

<p align="center"><img src="https://codeberg.org/truewulf/nswiv/raw/branch/main/assets/nswiv.png" alt="nswiv"></p>

neo simple wayland image viewer. a fork of [swiv](https://git.sr.ht/~shrub900/swiv) with ideas borrowed from
[nsxiv](https://codeberg.org/nsxiv/nsxiv): keyboard and mouse input, image navigation, zoom and pan,
fullscreen, slideshow, GIF, SVG, EXIF orientation, a status bar
and HiDPI output.

## build

it needs a wayland compositor, wld, pixman, xkbcommon, fontconfig and
freetype. it builds with make; the binary is ./nswiv.

```sh
git clone https://codeberg.org/truewulf/nswiv
cd nswiv
make
make install PREFIX=$HOME/.local
```

## usage

```text
nswiv [-b] [-f] [-S sec] file...
```

- `-b` always show the status bar
- `-f` start in fullscreen
- `-S sec` start a slideshow with the given interval
- `-v` version

a single file argument loads all images of its directory, sorted by name,
starting at that file. a directory argument loads its images, sorted by
name. several arguments are loaded as given.

supported: jpg, jpeg, png, bmp, tga, psd, gif, pic, pnm, ppm, pgm, svg.
svg is rendered as vector and re-rasterized on zoom.

## keys

| key | action |
| --- | --- |
| `q` | quit |
| `n`, `p` | next/previous image |
| `+`, `=` | zoom in |
| `-` | zoom out |
| `w` | fit image to window |
| `h`, `j`, `k`, `l` | pan when zoomed in |
| `f` | toggle fullscreen |
| `<`, `>` | rotate left/right |

keys are bound in the config and work regardless of the keyboard layout

### mouse

- drag - pan
- Ctrl+wheel - zoom at pointer

## config

`~/.config/nswiv/config` is read on every start, no rebuild needed: one
`key = value` per line. see extra/nswiv.conf for the annotated template.

## extra

extra/imgv (installed as nswiv-unsupported) opens formats nswiv cannot
decode by converting them with imagemagick first.

## license

ISC, see LICENSE.
