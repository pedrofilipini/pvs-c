# The dashboard password

Anyone who can open pvsapp's dashboard can look at it: that's what lets everyone at home, and
every phone on the home Wi‑Fi, see the solar system without signing in. A few things on the
dashboard **change** something, though, and those can be put behind a password, the
*dashboard password* (`admin_password` in `pvsapp.ini`):

| On the dashboard | Without a password | With a password |
|---|---|---|
| Looking at everything | Anyone on your network | Anyone on your network (unchanged) |
| **Add a phone** (*System › Away from home*): makes the pairing QR code | Anyone on your network | Only who knows the password |
| **Remove** a paired phone | Anyone on your network | Only who knows the password |
| Adding and removing history files (*History › Add your history*) | Off | Only who knows the password |
| Saving electricity prices (*History › Prices…*) | Off | Only who knows the password |

Without a password nothing changes: *Add a phone* works with one click, as it always has. The
password is asked for each time you add, remove or save something, and never stored in the browser.
A phone that is already paired keeps working: the password is only needed to add or remove
one. The phone app itself never asks for it.

## Share your Wi‑Fi with guests? Set a password

A **paired phone** sees your solar data from anywhere, for as long as it stays paired: not
only how much your panels make, but also **how much electricity your home uses, hour by hour**.
That shows when people are home, when they go to bed, and when the house is empty for a week.

Without a password, anyone on your home Wi‑Fi can open the dashboard, click **Add a phone** and
pair their own phone in under a minute: a visitor, a babysitter, a tenant, a neighbour who
once got the Wi‑Fi password, or a family member you'd rather not have watching. They don't
need to know anything about pvsapp; the dashboard explains every step. After they leave, their
phone keeps seeing your data until someone removes it.

**Set a password if:**

* guests, tenants, babysitters, cleaners or neighbours get your Wi‑Fi password;
* you rent out a room, a flat or the whole house (Airbnb and the like);
* the Wi‑Fi is shared with another household;
* you simply want to be the only one who decides which phones are paired.

**Also good to know:**

* **A guest network** is the other way to keep guests out: most routers can make a second
  Wi‑Fi for visitors, which can't reach the devices on the main one. The computer running
  pvsapp stays on the main network; guests can't open the dashboard at all.
* **pvsapp tells you when a phone is paired.** For two weeks after a phone is paired, the
  dashboard shows a banner on every tab with its name and when it was paired, until you click
  **I know this phone** (each browser asks once). The phone list under *System › Away from home*
  always shows every paired phone, when it was paired and when it last connected.
* **Removing a phone** cuts it off at once: it can't connect from outside the home any more.
  (On the home Wi‑Fi it can still open the dashboard, like any other device there.)
* **The password doesn't hide the dashboard** from your own network. To keep the dashboard to
  one computer, see `http_bind` in [APP.md](APP.md#configuration).

## Setting the password

Choose something that isn't your Wi‑Fi password, and that guests can't guess. It can have any
characters. After 5 wrong tries in 15 minutes, pvsapp accepts none for 15 minutes.

### Windows

1. Right-click pvsapp's icon in the tray (next to the clock; it may be under the **^** arrow)
   and choose **Settings**.
2. Open the **History** tab.
3. Under **Changes on the dashboard**, type the password in **Password**.
4. Click **Save and restart**.

To change it, type a new one; to remove it, empty the field. Then **Save and restart**.

### Linux and Raspberry Pi (the package)

Over SSH (or in a terminal on the Pi), open the settings:

```bash
sudo nano /opt/pvsapp/pvsapp.ini
```

Find the line `admin_password =` (**Ctrl+W**, type `admin_password`, **Enter**) and put the
password after the `=`:

```ini
admin_password = correct-horse-battery
```

Save with **Ctrl+O**, **Enter**, exit with **Ctrl+X**, and restart pvsapp:

```bash
sudo systemctl restart pvsapp
```

Installed with `make install` instead of the package? The file is in the same place.

### macOS

```bash
nano /usr/local/pvsapp/pvsapp.ini
```

Set `admin_password = ...` as above, save (**Ctrl+O**, **Enter**, **Ctrl+X**), then restart
pvsapp:

```bash
sudo launchctl kickstart -k system/com.pvsapp.collector
```

### Docker

The settings are in the container's volume. Copy the file out, edit it, copy it back and
restart:

```bash
docker cp pvsapp:/data/pvsapp.ini .
nano pvsapp.ini                          # set admin_password = ...
docker cp pvsapp.ini pvsapp:/data/pvsapp.ini
docker restart pvsapp
```

### Check that it works

Open the dashboard, go to **System › Away from home** and click **Add a phone**: it should ask
for the password before it shows the QR code. (Away from home has to be on for that button to
appear; *History › Add your history* asks for the same password.)

## Forgot the password?

It's in the settings file in plain text, readable only by whoever runs pvsapp: on Windows
Settings › History shows it (as dots: type a new one), elsewhere open the file as above and
look at `admin_password`. Set a new one the same way and restart.

## Check the phones that are already paired

Setting a password stops new pairings; it doesn't remove phones paired before. Look at
**System › Away from home** once: every phone is listed with its name, when it was paired and
when it last connected. Click **Remove** next to any you don't know (the dashboard now asks for
the password).
