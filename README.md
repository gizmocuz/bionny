# Bionny poller (ESP32)

Reads a Bionny fitness band over Bluetooth Low Energy with an ESP32 and sends
heart rate, HRV, stress, oxygen level, sleep, blood pressure and activity to
your home automation system by MQTT auto discovery. Works with **Domoticz**
(including a custom overview page) and can be used with **Home Assistant**.
No phone or cloud account is involved in the readings.

- Everything is set on the poller's own web page; no editing of source files.
- One ESP32 is enough. Add more to cover more of the house: one **master**
  publishes, the **slaves** read for it when they are closer to you.

Author: **GizMoCuz** · License: [MIT](LICENSE)

> This is an unofficial hobby project. It is not made, supported or endorsed by
> the makers of the Bionny band or app. It is **not a medical device**: the
> values come from a wrist sensor and some are rough estimates.

## Screenshots

The overview page in Domoticz (sample data):

![Bionny overview page in Domoticz](docs/domoticz-overview.png)

The web page of the master (sample data):

![Web page of the ESP32 poller](docs/web-page.png)

## What it does

Every 15 minutes one poller connects to the band, reads it and disconnects, so
the phone app can still use the band in between.

If the band is not found (you are away, or the phone holds the connection) it is
tried again after 2 minutes and nothing is published. Only today's data is read:
the next reading includes what was missed earlier that day, earlier days are not
fetched. The **Last reading** value shows how old the values are.

## What you need

- A Bionny band. Developed with a **Bionny 4.0** (hardware `H59B_V1.0`,
  firmware `H59B_1.00.00_260402`); other models and versions are untested.
- An **ESP32** board with Bluetooth, such as an ESP32 DevKit / NodeMCU-32S
  (tested with an ESP32-D0WD-V3; ESP32-S3, C3 and others are untested), placed
  within Bluetooth range of where you wear the band, and a USB cable.
- 2.4 GHz WiFi with internet access: the master gets the time from
  `pool.ntp.org`, and without it no history, sleep or time of reading is
  available.
- An MQTT broker, such as Mosquitto.
- Domoticz or Home Assistant.

## Setup

### 1. Get the code

Put it in a folder named `Bionny`: the Arduino IDE wants the folder to have the
same name as `Bionny.ino`.

```
git clone <repository-url> Bionny
```

### 2. Prepare the Arduino IDE

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. In **File > Preferences > Additional boards manager URLs** add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
3. In the **Boards Manager** install **esp32** by Espressif Systems (tested with
   3.3.11).
4. In the **Library Manager** install:

   | Library | Tested with |
   | --- | --- |
   | NimBLE-Arduino (h2zero) | 2.5.1 |
   | PubSubClient (Nick O'Leary) | 2.8 |
   | ArduinoJson (Benoit Blanchon) | 7.4.3 |

### 3. Upload

The first upload is by cable.

**Arduino IDE:** open `Bionny.ino`, select board **ESP32 Dev Module**, partition
scheme **Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)** and your port, then
upload.

**Command line (Windows, optional):** `upload.py` needs Python 3.9 or newer and
uses the compiler of an Arduino IDE installed for the current user.

```powershell
python upload.py --usb COM3     # by cable
python upload.py --ota          # over WiFi, see below
```

If the upload stops with "Wrong boot mode detected", hold **BOOT** on the board
while it says "Connecting....", and release it once it is connected. A capacitor
of about 10 uF between EN and GND usually removes the need.

### 4. Enter your settings

A new poller opens a WiFi network named `Bionny-setup-XXXX`.

1. Join it with a phone or computer. The settings page usually opens by itself;
   otherwise browse to `http://192.168.4.1/`.
2. Fill in at least the **device password** (twice), your **WiFi** network and,
   to publish anything, the **MQTT** broker.
3. Press **Save and restart**. The poller joins your network and is then at
   `http://bionny-poller.local/` (or the name you gave it).

If it cannot join your network, the setup network comes back after about a
minute, now protected with the device password.

To change a setting later, open **Settings** at the bottom of the web page and
log in as `admin` with the device password. Saved passwords are not shown; leave
such a field empty to keep it.

| Setting | Default | Meaning |
| --- | --- | --- |
| Role | master | **master** publishes to MQTT; **slave** reads for a master |
| Name | `bionny-poller` | network name: `http://<name>.local/`. A slave left at the default adds four characters of its own ID |
| Device password | none | 8 to 63 characters, for the settings page, the setup network, uploads over WiFi and the messages between pollers. Use the same on all pollers |
| Network name, WiFi password | none | your WiFi (2.4 GHz); empty password for an open network |
| Master address (slave) | `bionny-poller.local` | the master's name followed by `.local`, or its IP address |
| Band address | empty | Bluetooth address of your band; empty = the first device whose name starts with `Bionny` |
| Minutes between readings | 15 | 5 to 1440 |
| Minutes between blood pressure | 0 | 0 = only on request |
| Year of birth | 0 | for the cardio fitness estimate; 0 = no estimate |
| Time zone | Central Europe | [POSIX TZ string](https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv) |
| Device ID | empty | the ID the sensors belong to; empty = the ESP32's own |
| Broker, Port, User, MQTT password | none, 1883 | your MQTT broker; empty broker = nothing is published. Enter the password again after changing the broker, port or user |
| Discovery prefix | `homeassistant` | MQTT auto discovery "config topic" |
| State topic | `bionny/state` | topic for the values |

A slave only needs the first five rows; it gets what it needs of the rest from
the master.

**Starting over:** hold the **BOOT** button for 5 seconds while the poller is
running. This clears the settings (not the software). Use it when you forgot the
device password.

### 5. Check that it works

Wear the band and switch Bluetooth off on your phone, or close the app: the band
accepts one connection at a time. Browse to `http://bionny-poller.local/`; the
first reading starts about 45 seconds after the poller. The serial monitor
(115200 baud) shows the address of the band that was found, which you can enter
as **Band address**; it also takes `p` to read right away and `b` to also measure
the blood pressure.

### Updating over WiFi

Once a poller is on your network it can be updated without a cable; it asks for
its device password.

- **Arduino IDE:** the poller shows up as a network port.
- **Command line:** put the password on a single line in a file named
  `ota_password.txt` next to `upload.py` (git ignores it), then run
  `python upload.py --ota`, or `python upload.py --ota <name>.local` for another
  poller. A line `#define OTA_PASSWORD "password"` works too.

Settings are kept across updates. To change the device password, save the new
one on the settings page, then update `ota_password.txt`.

## Several pollers, one band

To cover more of the house, use several ESP32s, for example one downstairs, one
upstairs and one in the bedroom. Upload the same software to all of them:

1. Set up one as the **master**. It has to stay powered; it also reads the band
   itself.
2. Set up each other one as a **slave**: the same device password, your WiFi, a
   name of its own, and the master's address.

The master's web page lists all pollers, how strong each last heard the band and
which one reads it.

How the band is shared, to connect to it as little as possible:

- **One poller reads**, and it keeps doing so as long as it succeeds, also when
  another one has a better signal.
- A failed reading is tried again after 2 minutes. After **two failures** all
  pollers listen for the band, which does not connect to it, and the one with the
  strongest signal reads. If that fails, the next one tries. The one that just
  failed sits that round out.
- When nobody hears the band (you are away, or the phone holds the connection)
  they listen again every 2 minutes and no poller connects.
- A poller that stops reporting (switched off, WiFi gone) is replaced.
- There are never two readings at the same time. The buttons on any poller's page
  go through the master; the poller that reads carries them out.
- A slave does nothing with the band while it cannot reach the master, and keeps
  trying to reach it. When the master is down, nothing is read.
- A result that could not be sent is kept for 10 minutes.

The master and slave part has been tested in a simulation and on two ESP32 boards
(checking in, a button pressed on the slave, the master going away and coming
back). **Handing the reading over between two boards that both hear the band, and
choosing by signal, have only been tried in the simulation.** If a slave cannot find the
master by its `.local` name, enter the master's IP address (and give the master a
fixed address in your router).

For a **second band**, use another master with its own band address and state
topic, and give it another name. In the Domoticz overview page, fill in the idx
numbers in `IDX` to choose the band.

## Web page

`http://<name>.local/` shows the last values and has buttons to read the band and
to measure the blood pressure. `/json` gives the same as JSON. A slave's page
shows whether it reaches the master and what it read itself; the values of all
pollers are on the master's page.

## When WiFi is down

A poller that loses your network keeps trying every 30 seconds. After a minute it
also opens its setup network (protected with the device password), where you can
change the settings, for example after a new router. While someone uses that page
the retries pause. The setup network closes when your network is back; after
12 hours without it the poller restarts. The band is not read meanwhile.

## Domoticz

1. Add hardware **MQTT Auto Discovery Client Gateway** for the same broker, with
   the same discovery prefix. Domoticz must accept new devices:
   **Setup > Settings**, tab **System**, "Accept new Hardware Devices" (on by
   default).
2. The devices appear under **Setup > Devices** once they have received a value.
   The very first reading can be missed while Domoticz is still creating them;
   the next one fills them.

### Overview page

`domoticz/Bionny.html` is a custom page with the latest values, blood pressure
status, last night's sleep, activity, charts per day, month or year and a table
per day. It uses a dark theme. Tested with Domoticz 2026.4.

1. Copy the file to the `www/templates` folder of Domoticz.
2. Enable the **Custom** menu for your user (in the user settings under
   **Setup > Users**), if it is not already on.
3. Refresh the browser and choose **Custom > Bionny**. When it is your only
   custom page, the menu is simply called **Bionny**.

The page finds the devices by their device ID, so no idx numbers are needed;
enable them in Domoticz first if they were not added automatically. To pick
devices yourself (for example with two bands), fill in their idx in `IDX` at
the top of the script.

### Around midnight

Steps, distance, calories, active time and sleep belong to one day. In the month
graph the daily maximum is the day's value. Domoticz keeps logging the last
value for a while, so:

- the last reading of the day is taken at about 23:48 (steps after that are not
  recorded);
- at 23:57 these values are published as 0, so yesterday's do not show up in
  today's graph;
- no reading is scheduled between 23:54 and 00:05, and one asked for with a
  button then only publishes the blood pressure.

If the master or the MQTT connection is down at 23:57, the zeros follow as soon
as it is back, before the next reading; yesterday's values can then still show
up at the start of the new day's graph. This assumes Domoticz's short log
interval is 5 (default) or 10 minutes.

The other values (heart rate, HRV, stress, oxygen, blood pressure, estimates)
are not zeroed. Domoticz keeps logging them for up to an hour (its sensor
timeout) after the last reading, so the first hour of a day can still hold
values of the evening before, and those count in that day's minimum and average.

## Home Assistant

The poller uses Home Assistant's MQTT discovery format. Set up the **MQTT**
integration for the same broker; with the default discovery prefix
`homeassistant` a device called **Bionny** appears with all sensors.

The project was developed with Domoticz and **has not yet been tested on a Home
Assistant installation**. How it is meant to behave:

- A message only holds the values that are available at that moment; sensors keep
  their last value when theirs is missing.
- Numeric sensors have a state class, so Home Assistant keeps long-term
  statistics. Steps, distance, calories and active time are `total_increasing`.
- Values are not retained. When Home Assistant starts, it announces itself on
  `homeassistant/status`; about 15 seconds later the master sends its last
  reading again, if that is not older than one poll interval (plus 2 minutes).
  Blood pressure is only repeated within 5 minutes of the reading, so it can stay
  unknown until the next measurement.
  The master listens on `<discovery prefix>/status`: if you change the prefix,
  change Home Assistant's birth message topic to match.
- The day totals and sleep values are set to 0 shortly before midnight (see
  above); for sleep, those zeros count in the long-term mean and minimum.
- The overview page is for Domoticz only.

Reports and improvements are welcome.

## Values

| Value | Source |
| --- | --- |
| Heart rate | band, newest 5-minute sample (at most 1 hour old) |
| HRV, Stress, Oxygen level | band, newest sample (at most a few hours old) |
| HRV today | average of today's HRV samples |
| Sleep, deep, light, REM, awake, start, end | band, last night (total includes awake, like the app) |
| Blood pressure systolic, diastolic, status | measured by the band, see below |
| Steps, running steps, distance, active time | band, today's totals |
| Calories | band, today (assumed unit, compare with the app) |
| Band battery, charging | band (the charging flag is not verified) |
| Last reading | time of the reading |
| Resting heart rate | **estimate**: average of today's lowest 10 % of samples |
| HRV / RHR | **estimate**: HRV today divided by resting heart rate |
| Cardio fitness | **estimate** (VO2 max): 15.3 x (208 - 0.7 x age) / resting heart rate; needs the year of birth |

The estimates are calculated here and will differ from the app, whose formulas
are not known. **Bionny age is not available**: the app calculates it itself.

A value that the band does not have (yet) is not published.

Sleep is published once it ended more than an hour ago, and then with every
reading for the rest of the day, so a night that is still going on does not get
logged. The web page shows it as soon as the band reports it. The band decides
what counts as asleep or awake: lying still can count as sleep, and short moments
awake may not show.

### Blood pressure

The band keeps no blood pressure history, so it has to measure: press **Measure
blood pressure** on a web page, wear the band and hold still for about a minute.
To measure automatically, set **Minutes between blood pressure** (uses more of
the band's battery). Wrist estimates are not a medical measurement.

It arrives as three sensors, as discovery has no combined blood pressure device:
**systolic** and **diastolic** (mmHg), and a **status** text, for example
`Optimal (118/76)`.

The status follows the European (ESH 2018) categories, plus Low:

| Status | Systolic / diastolic |
| --- | --- |
| Very high | 180 or more, or 110 or more |
| High | 140 or more, or 90 or more |
| High normal | 130 or more, or 85 or more |
| Low | below 90, or below 60 |
| Normal | 120 or more, or 80 or more |
| Optimal | below 120 and below 80 |

The first row that matches counts. It describes one measurement, it is not a
diagnosis.

## MQTT topics

Only the master uses MQTT.

- `bionny/state` (the state topic): the values as JSON, not retained.
- `bionny/state/availability`: `online` / `offline`, says whether the master is
  on, not whether the band is near. The sensors do not use it, because Domoticz
  would log old values again on every reconnect; check **Last reading** to see
  how current the values are.
- `<discovery prefix>/<component>/<device ID>/<sensor>/config`: discovery,
  retained.
- `<discovery prefix>/status` (the master listens): `online` from Home Assistant
  or Domoticz makes it send the last reading again.

## Coming from version 1

Settings are no longer taken from `secrets.h`; enter them on the web page after
the update. The same board keeps its device ID, so your sensors and their history
stay. If you used `SHARED_ID`, enter that as the master's **Device ID**.

For the first update over WiFi, `ota_password.txt` has to hold the password the
board still has (your old `OTA_PASSWORD`). `secrets.h` can be deleted once all
works.

## Troubleshooting

| Problem | Check |
| --- | --- |
| "Band not found" | Is the band in range and charged? Is the phone connected to it? Is the band address right? |
| No setup network | Wait a minute without WiFi; hold BOOT for 5 seconds to start over |
| A slave says "master unreachable" | The master address; try the master's IP address |
| A slave says "refused" | The device password must be the same on both |
| No devices in Domoticz or Home Assistant | The MQTT line at the bottom of the master's page, the discovery prefix, and in Domoticz whether new hardware is allowed |
| No sleep | It is published an hour after you woke up, and only on that same day |
| No cardio fitness | Set the year of birth; a resting heart rate also needs at least an hour of samples that day |
| No blood pressure | Wear the band snugly and hold your arm still |
| Upload over WiFi fails | Password, Windows firewall (the ESP32 connects back to the PC), same network |

## Security

Meant for your own home network.

- **The status pages have no login**: anyone on your network can see your health
  data and start a reading.
- The settings page asks for the device password, but there is no HTTPS: what you
  save there crosses your network unencrypted. During the **first setup** the
  setup network is open, so do that where nobody else is listening, and finish it
  soon: until then anyone nearby can configure the poller.
- Messages between pollers are signed with the device password, so others cannot
  fake readings or order measurements. They are not encrypted, and a weak
  password can be guessed from recorded messages: pick a long one.
- MQTT is not encrypted (port 1883).
- The passwords are stored unencrypted in the ESP32: whoever has the board can
  read them. Hold BOOT for 5 seconds before giving it away, and use **Erase All
  Flash** on the next upload to wipe them properly.
- The ESP32 only queries the band, apart from starting and stopping a blood
  pressure measurement. It does not change the band's settings or clock.

## Files

| File | Contents |
| --- | --- |
| `Bionny.ino` | start and main loop |
| `net.cpp` | WiFi, setup network, updates over WiFi, BOOT button |
| `web.cpp` | status and settings pages |
| `settings.h`, `settings.cpp` | the settings, their rules and storage |
| `band.cpp` | Bluetooth communication with the band |
| `ble_task.cpp` | runs Bluetooth apart from the rest |
| `scheduler.h` | which poller reads, and when |
| `master.cpp`, `slave.cpp` | the two roles |
| `link.h`, `link.cpp` | signed messages between them |
| `reading.h` | one reading of the band |
| `mqtt_ad.cpp` | MQTT auto discovery and publishing |
| `app.h`, `config.h` | shared declarations and fixed values |
| `upload.py` | command line build and upload |
| `domoticz/Bionny.html` | Domoticz overview page |
