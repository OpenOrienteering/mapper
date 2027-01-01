---
title: Command line interface
authors:
  - Michael Behrens
  - Kai Pastor
last_modified_date: 01 January 2027
parent: Reference
nav_order: 0.5
---

## Introduction

The command line interface (CLI) offers selected OpenOrienteering Mapper
functions at the command line. This can be used in automated workflows.
The CLI is included in the main Mapper binary.

Error messages and warnings are printed to the standard error stream
aka stderr.

Note that on Windows, graphical applications like Mapper cannot send text
to the console or standard streams. Valid CLI actions can be performed,
but there will be no warnings, error messages, or information texts
on the console.


## Usage

CLI operations are invoked by passing options to the Mapper binary.
Key options to be used as the first argument are the following:

| Option              | Description                                  |
|---------------------|----------------------------------------------|
| `-h`, `--help`      | Displays help on command line options.       |
| `--help-all`        | Displays help including Qt specific options. |
| `--cli <command>`   | Invokes the given CLI command.               |


## Commands

The following CLI commands are supported for the `--cli` option:

| Command             | Description                                  |
|---------------------|----------------------------------------------|
| `export`            | Export the map to PDF and image formats.     |
| `save-as`           | Save to map or geospatial vector format.     |
| `list-file-formats` | List all available file formats.             |

Commands may have additional options which can be also displayed:

```bash
Mapper --cli export -h
```


### `export`

Exports a map to PDF or image formats (PNG, JPEG, TIFF, BMP, WEBP, …).

Options:

| Option                     | Description                  | Comment      |
|----------------------------|------------------------------|--------------|
| `-h`, `--help`             | Show help for this command.  |              |
| `-i`, `--input <path>`     | Input map file.              | *required*   |
| `-o`, `--output <path>`    | Output file path.            | *required*   |
| `--output-format <id>`     | Output format ID (e.g. `pdf`, `png`, `jpg`). | When not specified, the format is derived from the file extension. |
| `--full-map`               | Export the full map extent instead of the saved print area. | |
| `--dpi <dpi>`              | Output resolution in DPI.    | default: 300 |
| `--transparent-background` | Use transparent background instead of white. |              |

Examples:

```bash
# Export to PDF
Mapper --cli export -i map.omap -o map.pdf

# Export full map extend to PNG at 600 DPI
Mapper --cli export -i map.omap -o map.png --dpi 600 --full-map
```

### `save-as`

Save a map to another map format (e.g. OMAP, XMAP, OCD) or geospatial vector format.

Options:

| Option                     | Description                  | Comment      |
|----------------------------|------------------------------|--------------|
| `-h`, `--help`             | Show help for this command.  |              |
| `-i`, `--input <path>`     | Input map file.              | *required*   |
| `-o`, `--output <path>`    | Output file path.            | *required*   |
| `--output-format <id>`     | Output format ID (e.g. `XML`, `OCD`, `OCD9`). | When not specified, the format is derived from the file extension. |
| `-q`, `--quiet`            | Do not print warnings (unless failing). |   |

Examples:

```bash
# Convert between native formats
Mapper --cli save-as -i map.omap -o map.xmap

# Convert to specific OCD format
Mapper --cli save-as -i map.omap -o map.ocd --output-format OCD9

# Implicit geospatial vector format selection by extension
Mapper --cli convert -i map.omap -o map.gpx
```


### `list-file-formats`

Display the file formats which can be chosen for other commands.
This list may vary subject to the configuration of libraries
(Qt, GDAL) provided with Mapper or by the operating system.
This command has no options.


Examples:

```bash
Mapper --cli list-file-formats
```
