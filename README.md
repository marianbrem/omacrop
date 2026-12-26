# Omacrop

Crop an image to the shape of your display, to a square, or to any shape you like. Open an image, choose which display it is for, or Square or Custom, move or resize the crop, and save. It follows your Omarchy theme and language.

![Omacrop cropping a wallpaper to 21:9](docs/screenshot.png)

The original is never changed. The crop is saved beside it with the aspect ratio in its name: `city.jpg` becomes `city-21x9.jpg`, then `city-21x9-2.jpg` if that name is taken. JPEG, PNG, WebP, TIFF and BMP keep their format; anything else is saved as PNG. The crop keeps the image's own pixels and is never scaled.

The crop has the display's exact shape, while the name uses the common one: a 3440×1440 display is 43:18, and everyone calls it 21:9. A square is saved as `city-1x1.jpg`, and a custom crop goes by its size in pixels, such as `city-1200x700.jpg`.

## Set as background

Press B to save the crop and make it the background of the display it is for. Square and custom crops aren't for a display, so they can't be set. The other displays keep theirs.

Omarchy has one background for every display, so the first time, Omacrop adds a small plugin to the Omarchy shell, in `~/.config/omarchy/plugins/omacrop.background`, that draws the crop over it on that display. The crop belongs to the theme and background it was set over: choose another in Omarchy and that shows instead, go back and the crop returns. The lock screen keeps Omarchy's background. To stop using it, run `omarchy plugin disable omacrop.background`.

## Use

Open Omacrop from the app launcher, or run `omacrop photo.jpg`. Dropping an image on the window opens it too. Drag inside the crop to move it, drag an edge or corner to resize it, or scroll to resize it around its middle. A custom crop's sides move one by one; the others keep their shape.

| Key | Action |
| --- | --- |
| O, Ctrl+O | Open an image |
| Space, Enter, Ctrl+S | Save the crop as a new image |
| B | Save the crop and set it as the display's background |
| 1–9, Tab | Choose the display |
| S | Crop to a square |
| C | Crop to any shape |
| Arrows | Move the crop by 10 pixels |
| Shift+arrows | Move the crop by one pixel |
| + / − | Resize the crop |
| R | Reset the crop |
| ? | Show or hide the shortcuts |
| Q | Quit |

## Build

```sh
bin/build
bin/test
cmake --install build --prefix ~/.local
```

The file picker is adapted from [Omacut](https://github.com/omacom/omacut).
