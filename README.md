# OpenOrienteering Mapper Cimbor Fork

![Mapper Screenshot](https://www.openorienteering.org/mapper-manual/pages/images/main_window.png)

**OpenOrienteering Mapper Cimbor Fork** is an unofficial Windows fork of
[OpenOrienteering Mapper](https://www.openorienteering.org/apps/mapper/), an
orienteering mapmaking program and a free and open source alternative to
existing commercial software. This fork is not affiliated with or endorsed by
the OpenOrienteering project. The original program and this fork are free
software licensed under the GNU General Public License v3 (see [License](#license)).

The fork is based on the upstream development branch as of December 2026 and
is currently built and tested on Windows only.

 - [Upstream Mapper Homepage](https://www.openorienteering.org/apps/mapper/)
 - [Upstream Manual](https://www.openorienteering.org/mapper-manual/)
 - [Fork Releases](https://github.com/servolku/mapper/releases)
 - [Fork Issue Tracker](https://github.com/servolku/mapper/issues)


## Release 0.9.8 (Windows)

The Windows x64 package is `OpenOrienteering-Mapper-Cimbor-Fork-0.9.8-Windows-x64.zip`.
Extract the archive and run `Mapper.exe`.

Only Windows has been tested. Android, macOS and Linux packages are not provided
with this release.


## Changes in this Fork

### Keyboard Movement of Selected Objects

- Move selected objects by 10 screen pixels with the arrow keys, or by 1 pixel while holding Alt.
- Group consecutive keyboard movements into a single undo step.
- Update the objects and selection frame immediately after each movement.
- Preserve map panning with arrow keys when no objects are selected.

### Traditional Context Menu

- Replaced the circular pie menu shown on right-click with a traditional list-style context menu.
- Kept all existing commands: Edit objects, Set point objects, Draw paths, Draw rectangles, Cut object, Cut free form hole, Switch dash direction, Connect paths, and Copy position.
- Added standard editing commands: Undo, Redo, Cut, Copy, Paste, Paste at original location, Delete, Duplicate, Select all, Select nothing, and Invert selection.
- Grouped commands with separators and reused the existing shared actions so their enabled states and keyboard shortcuts stay in sync with the menus and toolbars.

### Object Properties Window

- Added a dockable Object properties window, available from the View menu, the View toolbar, and the context menu.
- It shows the properties of the currently selected object: symbol, object and symbol type, rotation, bounding width and height, path length and area, point and part counts, closed state, point position, and text content and alignment.
- When no object is selected or multiple objects are selected, the window shows a corresponding message.
- Includes **Add node**, **Delete node**, and **Add/remove border** actions for the selected object.

### Node and Border Editing

- Added **Add node** and **Delete node** actions for the selected line or area, also available as Ctrl-click operations.
- Added **Add/remove border** for toggling the border along a single edge of an area, including areas with combined fill and outline symbols and lines covering the edge.
- Pressing Esc cancels a pending operation without changing the selection.

### Improved Line Joining

- **Connect paths** joins two selected lines with the same symbol by connecting their closest open ends, even when the ends are far apart.
- Coinciding ends are merged without adding a duplicate point, and remaining parts of multi-part objects are preserved.

### Measure Tool and Map Scale Calibration

- Added an interactive ruler tool: drag or click twice to measure a straight distance, drag the segment or its handles to adjust it, or hold Shift while dragging to measure along a freehand curve. Distances are shown in real-world meters.
- Added **Calibrate map scale...** to the Measure dock: enter the actual ground distance to stretch map objects, templates, and optionally symbols and georeferencing while keeping the map scale unchanged.

### Import Objects Tool

- Added an **Import objects** tool which vectors the clicked area or line from a raster underlay image using the area or line symbol selected in the Symbol dock.
- Magnetic north lines in the underlay are ignored when tracing objects, and the coordinates follow the current template transformation (move, scale, rotation).
- Added color tolerance settings and status messages for imported objects.

### Raster Map Import

- Added **Import raster map...** and **Create map from image (underlay only)...** to the File menu and the home screen.
- The wizard creates a new map from a raster image, with configurable image resolution or paper size, map scale, and symbol set.
- With automatic import enabled, the wizard detects and removes magnetic north lines, lets the cartographer choose reference colors, then creates area, line, and hatch objects. Imported objects are tagged with `generator=raster_import` and the whole import is a single undo step.
- With the underlay-only mode, the image is added as a template and objects can be imported later one by one with the Import objects tool.

### Colors

- A custom RGB color now defines the screen color even when custom CMYK values are set; the CMYK values remain in effect for printing.
- Editing CMYK values of a custom RGB color switches the screen color back to the CMYK-based color.

### Symbol Set and Documentation

- Added the ISSprOM v6.2024 symbol set for 1:4000 maps.
- Updated the user manual for the new tools, raster import, object properties, and color behavior.
- Added and extended automated tests for the new tools, raster importer, and custom RGB colors.

Tested on Windows only. Testing on Android, macOS, or Linux is welcome.

This fork keeps all upstream copyright notices and is distributed under the
same license (GPL v3). Fork-specific modifications are indicated by the fork
name and the notice in the About dialog.


## Reporting Issues and Asking for Help

Please report issues and suggestions for this fork in the
[fork issue tracker](https://github.com/servolku/mapper/issues).
Please make sure you provide all relevant information about your problem or idea.

Issues which also affect the original program can be reported to the
[upstream ticket system](https://github.com/OpenOrienteering/mapper/issues).


## Contributing

### Translating

Translations can be edited online on [Weblate](https://hosted.weblate.org/projects/openorienteering/mapper/). You can register/login with your Github account. Find out more about translation in our [wiki](https://github.com/OpenOrienteering/mapper/wiki/Translation).


### Writing Documentation

The upstream Mapper manual lives in its [own repository](https://github.com/OpenOrienteering/mapper-manual),
which contains all information for you to get started. The manual bundled with
this fork is maintained in [`doc/manual`](doc/manual) in this repository.


### Writing Code

For building Mapper from source see [`INSTALL.md`](INSTALL.md).
Pull requests are welcome in the [fork repository](https://github.com/servolku/mapper).

 - [Fork issue tracker](https://github.com/servolku/mapper/issues)
 - [Upstream issue tracker](https://github.com/OpenOrienteering/mapper/issues)
 - [API documentation](https://www.openorienteering.org/api-docs/mapper/)
 - [Upstream developer wiki](https://github.com/OpenOrienteering/mapper/wiki)


## License

Mapper and this fork are licensed under the
[GNU GENERAL PUBLIC LICENSE Version 3](https://www.gnu.org/licenses/gpl.html).
