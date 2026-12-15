# Panel layout (roof map)

pvsapp can show your panels where they are on the roof, each one coloured by how much it is
producing. This is optional: without a layout, everything works and the panels are shown in
serial-number order.

There are two ways to describe the roof. Both use the same setting, `panel_layout`:

| | What you give | What you get |
|---|---|---|
| **Typed rows** | the rows of panels, typed in: `- 12 34 - / 21 43 65 87 / …` | a neat grid of rows and columns |
| **Layout file** | the path of a `.csv` file with each panel's position and angle | the roof drawn as it is laid out, each panel at its place and angle |

Pick one. If `panel_layout` is empty, there is no roof map.

## Where the layout shows

* **Dashboard → Overview → Panels**, *Roof* view: the map, coloured by power now or energy
  today (*Grid* view lists the panels without the map). Click a panel for its details.
* **Solar phone app**: the *Panels* tab and each day's screen in *History*. Tap a panel for
  its details.
* **Row and position labels** such as `R2·3` (row 2, panel 3, counting from the top left) on
  the dashboard's panel lists and charts, and the `roof_position` column of panel CSV exports.

Panels the PVS reports but the layout doesn't place are listed under "Not placed". Places in
the layout with no panel the PVS knows, for example a panel that was removed, show as "No data".

## Typed rows

Describe the roof row by row, top row first: rows separated by `/`, panels within a row by
spaces. Each panel is given by the last digits of its microinverter serial number, with
enough digits to be unique (2 are usually enough); `-` is an empty position.

```ini
panel_layout = - 12 34 - / 21 43 65 87 / 18 29 30 47 / 52 63 74 96
```

draws

```
      [..12] [..34]
[..21] [..43] [..65] [..87]
[..18] [..29] [..30] [..47]
[..52] [..63] [..74] [..96]
```

The serial numbers are listed on the dashboard (*Panels* tab, or the *Grid* view) and by
`pvs-cli devices`. The panel map in the SunStrong app shows which panel is where.

On Windows, type the rows in **Settings → Panels → Roof layout**, one row per line.

## Layout file

A layout file gives each panel's real position, so the map can show a roof whose panels are
staggered or turned at an angle.

### Format

A plain CSV file. The first line names the columns, then one line per panel:

```csv
serial_number,x,y,rotation
990000000000001,1000,600,225
990000000000002,1061,661,225
990000000000003,1123,723,225
990000000000004,902,698,225
```

| Column | Meaning |
|---|---|
| `serial_number` (or `serial`) | The panel's whole microinverter serial number, as the PVS reports it. |
| `x`, `y` | The centre of the panel. `x` grows to the right, `y` grows **downwards** (as on a screen). Any unit, as long as all panels use the same one. |
| `rotation` | The panel's angle in degrees, clockwise. `0` is a panel standing upright (taller than wide). Optional: missing or empty is `0`. |

An `azimuth` column (which way each panel faces, in degrees), when every panel has one, tells
pvsapp which panels share a face of the roof, so each is compared with its own face (see
[Roof faces](APP.md#roof-faces-panel_groups)). Other columns, such as SunStrong's
`orientation`, are ignored, and the columns can come in any order. Lines without a usable serial number or position are skipped.

The SunStrong cloud keeps the layout behind the SunStrong app's panel map in exactly this
form (a position and rotation for each panel), so an export of it works as it is. A file you
write yourself works too: measure or estimate each panel's centre on a sketch of the roof.

### How the map is drawn

* Each panel is drawn at its `x`, `y`, turned by its `rotation`. The numbers on the panels stay
  upright so they can be read.
* The panel size comes from the spacing: the usual distance between neighbouring panels in a
  row gives the width, the usual distance between rows gives the height. So the file needs no
  panel sizes.
* For the row and position labels, pvsapp turns the positions upright using the rotation of
  the first panel in the file, then groups panels whose centres are less than half a panel
  spacing apart (across the rows) into the same row. Rows are counted from the top of the
  upright picture, positions from the left.

This assumes all panels lie in rows facing the same way, as on most roofs. If the positions
can't be grouped into rows (more than 64 columns), pvsapp logs a warning and shows the panels
in serial order.

Limits: 256 panels, 64 KB file.

### Setting it up

1. Put the file where pvsapp can read it:

   | System | Suggested place | Notes |
   |---|---|---|
   | Raspberry Pi / Linux (`.deb`) | `/var/lib/pvsapp/panels_layout.csv` | The service can't read anything under `/home`. Copy it with `sudo install -m 644 panels_layout.csv /var/lib/pvsapp/`. |
   | macOS | `/usr/local/pvsapp/panels_layout.csv` | |
   | Windows | the folder with `pvsapp.ini`, or any folder | |

2. Set `panel_layout` to the file's full path:

   ```ini
   panel_layout = /var/lib/pvsapp/panels_layout.csv
   ```

   On Windows, type the path in **Settings → Panels → Roof layout** (for example
   `C:\Users\you\Documents\panels_layout.csv`). A path ending in `.csv` is kept as typed.

   The value must end in `.csv`: that is how pvsapp tells a file from typed rows.

3. Restart pvsapp (on Linux: `sudo systemctl restart pvsapp`). It reads the file only when it
   starts, so restart it again after changing the file.

4. Check the log. It shows one of:

   | Log line | Meaning |
   |---|---|
   | `Roof map: 14 panels in 4 rows from …` | Loaded. |
   | `Roof map: cannot open …` | Wrong path, or pvsapp may not read it (see step 1). |
   | `Roof map: … needs columns serial_number, x and y (and rotation)` | The first line doesn't name the columns. |
   | `Roof map: no panels in …` | No line had a usable serial number and position. |
   | `Roof map: the positions in … don't form rows …` | The positions couldn't be grouped into rows. |

   On Linux: `journalctl -u pvsapp | grep "Roof map"`. In each of the warning cases the
   dashboard shows the panels in serial order, as without a layout.

To go back to typed rows or no map, change `panel_layout` and restart.

### Requirements

The drawing needs pvsapp 0.4.9 or later. The Solar app draws it from version 0.7.1; older
versions of the app show the rows worked out from the file as a plain grid.

### Privacy

The file holds your panels' serial numbers. pvsapp only reads it; the positions are sent to the
dashboard and the Solar app like the rest of your data, and nowhere else. Keep the file out of
public places such as a GitHub repository.

## For developers

The file is read by `src/pvsapp_map.inc`, shared by the Windows, Linux and macOS versions.
With a layout file:

* `/api/state` → `config.panel_layout` holds the rows worked out from the file, with whole
  serial numbers as the entries (same form as typed rows), and `config.panel_map` holds
  `{"w": …, "h": …, "panels": [[serial, x, y, rotation], …]}`: `w` and `h` are the spacing of
  panels in a row and of rows, in the file's unit.
* `/api/mobile/summary` and `/api/mobile/day` → the same as `panels.layout` and `panels.map`.

Without a file, `panel_map` / `map` are left out and `panel_layout` / `layout` is the typed
value, as before.
