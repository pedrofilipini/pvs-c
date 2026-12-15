# Adding your own history: templates

pvsapp only measures from the day it first runs. To add what your system made before that,
or while pvsapp was off, fill in one of these templates and drop it on the dashboard. The
templates hold made-up numbers: replace them with yours.

| You have | Template | What it gives |
|---|---|---|
| A total per **year** | [energy-per-year.csv](energy-per-year.csv) | Years on the History tab |
| A total per **month** (a bill, the installer's app, a notebook) | [energy-per-month.csv](energy-per-month.csv) | Months and years |
| A total per **day** | [energy-per-day.csv](energy-per-day.csv) | Months and years (days are added up) |
| **Hourly** (or more often) production | [readings-hourly.csv](readings-hourly.csv) | Curves through the day, and every day, month and year |
| **Hourly per panel** | [panel-reports-hourly.csv](panel-reports-hourly.csv) | Each panel's curves and daily energy |

Pick the most detailed one you have. Monthly totals are the easiest place to start.

## Step by step

1. **Download the template.** On GitHub, open the file and click *Download raw file*.
2. **Open it** in Excel, Google Sheets, LibreOffice or Numbers.
3. **Keep the first line** (the column names) exactly as it is.
4. **Replace the example rows** with yours: one row per year, month, day or hour. Delete the
   example rows you don't overwrite. Leave a cell empty when you don't know the value. Don't
   put 0 there, because 0 means "nothing was produced".
5. **Save as CSV:** *File › Save as / Download › Comma-separated values (.csv)*. Give it any
   name you like that ends in `.csv`.
6. **Add it on the dashboard:** *History › Add your history*, then choose the file or drop it
   on the card. The card then lists the file with what it added (dates and rows), and a
   **Remove** button to take it out again.

pvsapp never changes what it measured itself: a file only fills the gaps.

## Energy totals: year, month or day

```csv
Month,Solar (kWh),Consumption (kWh),Grid (kWh)
2018-01,353.8,536.0,182.2
2018-02,398.1,566.0,167.9
```

* **Solar:** what the panels produced, in kWh.
* **Consumption:** what the home used, in kWh. Leave the column empty if you don't know it.
* **Grid:** what came from the grid minus what was sent to it, in kWh. It is negative in a
  month when you sent out more than you took. You can leave it empty.
* Only the dates and **Solar** are required; the other columns can be removed.
* **Dates:** `2018` for a year, `2018-01` for a month, `2019-01-31` for a day. The dates your
  spreadsheet shows (`1/31/2019`, `31.01.2019`) work too.
* **Days are added up into months,** and only whole months are kept: a month with a day
  missing is left out, so that a partial month doesn't look like a bad one.
* The column names can also be in your own words or language: *Production*, *Generation*,
  *Yield* or *PV* for solar; *Usage*, *Home* or *Load* for consumption. A *Wh* or *MWh* in
  the name is converted.

## Hourly readings

```csv
time_local,solar_kw,solar_lifetime_kwh
2019-06-15 09:00,1.512,1003.871
2019-06-15 10:00,2.405,1006.276
```

* **time_local:** the date and time, as on your clock (`2019-06-15 09:00`). `6/15/2019 9:00 AM`
  and `15.06.2019 09:00` work too.
* **solar_lifetime_kwh:** the production meter's total. This is the column that counts:
  every day's, month's and year's energy is worked out from how much it rises.
* **solar_kw:** the power at that time, used to draw the curve. It can be left empty.

**Only have kWh per hour?** Make the total yourself in the spreadsheet. Say the hour's kWh is
in column B and the total in column C:

| | A | B (kWh in the hour) | C (`solar_lifetime_kwh`) |
|---|---|---|---|
| 2 | 2019-06-15 09:00 | 1.512 | `1000` (any starting number) |
| 3 | 2019-06-15 10:00 | 2.405 | `=C2+B3` |
| 4 | 2019-06-15 11:00 | 3.106 | `=C3+B4` (fill down) |

Then name column B `solar_kw` (an hour's kWh is the same as that hour's average kW) and
column C `solar_lifetime_kwh`. The time on each row is the **end** of its hour: the energy from
9:00 to 10:00 goes on the 10:00 row.

Optional columns, if you have them: `home_kw` and `grid_kw` (power), and
`home_lifetime_kwh` and `grid_net_lifetime_kwh` (totals, made the same way) for home use and
the grid.

## Hourly per panel

```csv
time_local,serial,ac_kw,lifetime_kwh
2019-06-15 10:00,990000000000001,0.214,2400.519
2019-06-15 10:00,990000000000002,0.207,2401.044
```

* **serial:** the panel's microinverter serial number, exactly as pvsapp shows it (*Panels*
  tab, or the panel's details). The example serials are made up: rows with a serial number
  pvsapp doesn't know are left out.
* **ac_kw:** the panel's power, **lifetime_kwh:** its total (made like the total above).
* One row per panel per hour, in any order.

## Good to know

* **Too big?** A file can hold up to 16 MB and 400,000 rows. For several years of hourly
  data, make one file per year.
* **Made a mistake?** Fix the file and add it again with the **same name**: it replaces what
  the old one added. Or click **Remove** next to it on the dashboard.
* **Joining pvsapp's own data:** if hourly totals run right up to the day pvsapp started, start
  or end your total at the value pvsapp shows for that moment. Otherwise the difference
  between the two totals is counted as energy on that day.
* More detail, and the dashboard's own CSV downloads (which can be added back as they are):
  [docs/APP.md › Adding history](../APP.md#adding-history).
