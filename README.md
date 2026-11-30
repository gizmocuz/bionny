# Bionny poller (ESP32)

Reads a Bionny fitness band over Bluetooth Low Energy with an ESP32 and sends
heart rate, HRV, stress, oxygen level, sleep, blood pressure and activity to
your home automation system by MQTT auto discovery. Works with **Domoticz**
(including a custom overview page) and can be used with **Home Assistant**.
No phone or cloud account is involved in the readings.

Author: **GizMoCuz** · License: [MIT](LICENSE)

> This is an unofficial hobby project. It is not made, supported or endorsed by
> the makers of the Bionny band or app. It is **not a medical device**: the
> values come from a wrist sensor and some are rough estimates.

## Screenshots

The overview page in Domoticz (sample data):

![Bionny overview page in Domoticz](docs/domoticz-overview.png)

The web page of the ESP32 itself (sample data):

![Web page of the ESP32 poller](docs/web-page.png)

## What it does

Every 15 minutes the ESP32 connects to the band, reads it and disconnects, so
the phone app can still use the band in between.

If the band is not found (you are away, or the phone holds the connection) the
ESP32 tries again every 2 minutes and publishes nothing. Only today's data is
read: the next reading includes what was missed earlier that day, earlier days
are not fetched. The **Last reading** value shows how old the values are.

## What you need

- A Bionny band. Developed with a **Bionny 4.0** (hardware `H59B_V1.0`,
  firmware `H59B_1.00.00_260402`); other models and versions are untested.
- An **ESP32** board with Bluetooth, such as an ESP32 DevKit / NodeMCU-32S
  (tested with an ESP32-D0WD-V3; ESP32-S3, C3 and others are untested), placed
  within Bluetooth range of where you wear the band, and a USB cable.
- 2.4 GHz WiFi with internet access: the time comes from `pool.ntp.org`, and
  without it no history, sleep or time of reading is available.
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

### 3. Fill in your settings

Copy `secrets.example.h` to `secrets.h` and fill it in. `secrets.h` is ignored
by git: never publish it. Write `\"` for a quote and `\\` for a backslash inside
a value.

| Setting | Default | Meaning |
| --- | --- | --- |
| `WIFI_SSID`, `WIFI_PASSWORD` | empty | your WiFi (2.4 GHz) |
| `OTA_PASSWORD` | empty | password for uploads over WiFi; empty = switched off |
| `MQTT_HOST`, `MQTT_PORT` | empty, 1883 | your MQTT broker; empty host = nothing is published |
| `MQTT_USER`, `MQTT_PASSWORD` | empty | broker login, if it asks for one |
| `MQTT_CONFIG` | `homeassistant` | auto discovery prefix ("config topic") |
| `MQTT_TOPIC` | `bionny/state` | topic for the values |
| `BAND_ADDRESS` | empty | Bluetooth address of your band; empty = the first device whose name starts with `BAND_NAME_PREFIX` |
| `BAND_NAME_PREFIX` | `Bionny` | see above |
| `POLL_SECONDS` | 900 | time between readings |
| `RETRY_SECONDS` | 120 | wait after a failed reading |
| `BP_MINUTES` | 0 | minutes between blood pressure measurements; 0 = only on request |
| `BIRTH_YEAR` | 0 | for the cardio fitness estimate; 0 = no estimate |
| `TIMEZONE` | Central Europe | [POSIX TZ string](https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv) |
| `DEVICE_HOSTNAME` | `bionny-poller` | network name of the ESP32 |
| `SHARED_ID` | empty | [several pollers for one band](#several-pollers-one-band) |

Upload again after changing a setting. Without WiFi (empty `WIFI_SSID`) the
clock cannot be set, so no history is read: only battery, activity and blood
pressure (on request, or every `BP_MINUTES`).

### 4. Upload

The first upload is by cable.

**Arduino IDE:** open `Bionny.ino`, select board **ESP32 Dev Module**, partition
scheme **Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)** and your port, then
upload. If you set `OTA_PASSWORD`, the board then also shows up as a network
port, and the IDE asks for that password when you upload over WiFi.

**Command line (Windows, optional):** `upload.py` needs Python 3.9 or newer and
uses the compiler of an Arduino IDE installed for the current user.

```powershell
python upload.py --usb COM3     # by cable
python upload.py --ota          # over WiFi
```

If the upload stops with "Wrong boot mode detected", hold **BOOT** on the board
while it says "Connecting....", and release it once it is connected. A capacitor
of about 10 uF between EN and GND usually removes the need.

OTA from Windows needs the firewall to let the ESP32 connect back to the PC. To
change the OTA password, upload by cable: over WiFi the board still expects the
old one.

### 5. Check that it works

Wear the band and switch Bluetooth off on your phone, or close the app: the band
accepts one connection at a time. Open the serial monitor at 115200 baud, or
browse to `http://bionny-poller.local/`. The serial monitor shows the address of
the band that was found, which you can put in `BAND_ADDRESS`. Send `p` to read
right away, `b` to also measure the blood pressure.

## Several pollers, one band

To cover more of the house, use several ESP32s, for example downstairs, upstairs
and in the bedroom. Without further settings they would each publish their own
sensors and each read the band, so set `SHARED_ID`:

1. Take the ID at the bottom of the first poller's web page
   (`BIONNY-` and 12 characters). Using it keeps your sensors and their history.
2. Add `#define SHARED_ID "BIONNY-..."` to `secrets.h` and upload that to **all**
   pollers, the first one included. They need the same `MQTT_TOPIC`,
   `MQTT_CONFIG` and broker, and one `secrets.h` can serve them all.
3. The first poller keeps its network name. The others add the last four
   characters of their own ID, for example `bionny-poller-1a2b`, shown on the
   serial monitor. Upload to those over WiFi with
   `python upload.py --ota bionny-poller-1a2b.local`.

Together they then behave like one poller:

- they all show up as one **Bionny** device;
- after a reading, the others leave the band alone until the next one is due;
- when several find the band, the one with the strongest signal goes first;
- `BP_MINUTES` counts for all of them together.

So the band is read about as often as by a single poller that is always in range.
A button on a web page still reads the band right away from that poller. Each web
page shows only the values that poller read itself, and says when another one
read the band. Without MQTT or network time a poller works on its own.

## Separate bands

For a second band, use a second ESP32 without `SHARED_ID` and give it its own
`MQTT_TOPIC`, `DEVICE_HOSTNAME` and `BAND_ADDRESS`. With the same topic, one
poller's values and midnight zeros also end up in the other's sensors. In the
Domoticz overview page, fill in the idx numbers in `IDX` to choose the band.

## Web page

`http://bionny-poller.local/` shows the last values and has buttons to read the
band and to measure the blood pressure. `/json` gives the same as JSON. The page
has no login and no settings.

## Domoticz

1. Add hardware **MQTT Auto Discovery Client Gateway** for the same broker, with
   the same discovery prefix (`MQTT_CONFIG`). Domoticz must accept new devices:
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
- no reading is scheduled between 23:54 and 00:05.

If the ESP32 or the MQTT connection is down at 23:57, the zeros follow as soon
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
  `homeassistant/status`; about 15 seconds later the poller sends its last
  reading again, if that is not older than one poll interval (plus 2 minutes).
  Blood pressure is only repeated within 5 minutes of the reading, so it can stay
  unknown until the next measurement.
  The poller listens on `<MQTT_CONFIG>/status`: if you change the discovery
  prefix, change Home Assistant's birth message topic to match.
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
| Cardio fitness | **estimate** (VO2 max): 15.3 x (208 - 0.7 x age) / resting heart rate; needs `BIRTH_YEAR` |

The estimates are calculated here and will differ from the app, whose formulas
are not known. **Bionny age is not available**: the app calculates it itself.

A value that the band does not have (yet) is not published.

Sleep is published once it ended more than an hour ago, and then with every
reading for the rest of the day, so a night that is still going on does not get
logged. The web page shows it as soon as the band reports it. The band decides
what counts as asleep or awake; short moments awake may not show.

### Blood pressure

The band keeps no blood pressure history, so it has to measure: press **Measure
blood pressure** on the web page, wear the band and hold still for about a
minute. To measure automatically, set `BP_MINUTES` in `secrets.h` (uses more of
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

- `bionny/state`: the values as JSON, not retained (change with `MQTT_TOPIC`).
- `bionny/state/availability`: `online` / `offline`, says whether the ESP32 is
  on, not whether the band is near. The sensors do not use it, because Domoticz
  would log old values again on every reconnect; check **Last reading** to see
  how current the values are. With `SHARED_ID` each poller has its own:
  `bionny/state/availability/BIONNY-<MAC>`.
- `bionny/state/shared` (only with `SHARED_ID`): who reads the band and when.
- `<MQTT_CONFIG>/<component>/BIONNY-<MAC>/<sensor>/config`: discovery, retained
  (`SHARED_ID` takes the place of `BIONNY-<MAC>`).
- `<MQTT_CONFIG>/status` (the poller listens): `online` from Home Assistant or
  Domoticz makes it send the last reading again.

## Troubleshooting

| Problem | Check |
| --- | --- |
| "Band not found" | Is the band in range and charged? Is the phone connected to it? Is `BAND_ADDRESS` right? |
| No devices in Domoticz or Home Assistant | The MQTT line at the bottom of the web page, the discovery prefix, and in Domoticz whether new hardware is allowed |
| No sleep | It is published an hour after you woke up, and only on that same day |
| No cardio fitness | Set `BIRTH_YEAR`; a resting heart rate also needs at least an hour of samples that day |
| No blood pressure | Wear the band snugly and hold your arm still, or set `BP_MINUTES` |
| OTA upload fails | OTA password, Windows firewall, same network |

## Security

- **The web page has no login**: anyone on your network can see your health data
  and start a reading. MQTT is not encrypted (port 1883). Use this on your own
  network only.
- The ESP32 only queries the band, apart from starting and stopping a blood
  pressure measurement. It does not change the band's settings or clock.
- `secrets.h` and compiled firmware contain your passwords; do not share them.
  `upload.py` builds into `%TEMP%\bionny-build`.

## Files

| File | Contents |
| --- | --- |
| `Bionny.ino` | WiFi, OTA and the polling schedule |
| `band.cpp` | Bluetooth communication with the band |
| `mqtt_ad.cpp` | MQTT auto discovery and publishing |
| `web.cpp` | web page |
| `app.h` | shared types and schedule times |
| `coordination.h` | rules for several pollers sharing one band |
| `config.h` | default settings |
| `secrets.example.h` | template for your `secrets.h` |
| `upload.py` | command line build and upload |
| `domoticz/Bionny.html` | Domoticz overview page |
