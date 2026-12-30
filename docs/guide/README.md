# Ondos installation guide and user manual

Ondos is a ball maze on a plate that two servos tilt. A person tilts it with a glove, or the laptop plays with an AI model or a PID controller. A camera above the plate finds the ball and reads the maze.

This guide is for a person who sets up or operates Ondos and does not know the project. Part 1 is done once per computer, Part 2 is for every use, Part 3 is for problems.

> **Draft.** Some values and paths still change before the final version; they are listed at the [end](#open-points-of-this-draft).

## Part 1: Installation

### 1.1 What you need

| Part | Details |
| --- | --- |
| Platform | ESP32-S3 N16R8, two MG996R servos, MPU6050, E-stop button, battery with main switch |
| Glove | ESP32-C3, MPU6050, vibration motor, battery |
| Plate | White 2 mm walls on a black 8 x 8 grid, four ArUco markers in the corners, a green exit marker |
| Ball | One colour that is not white, green or black |
| Camera | USB camera, fixed above the plate, that sees the whole plate and all four markers |
| Laptop | Windows 11 or Linux, with two free USB ports |

The signal wires, from the firmware. Both buttons and the E-stop contact connect their pin to GND:

| Board | Part | GPIO |
| --- | --- | --- |
| Platform | Servo signal x / y | 4 / 5 |
| Platform | MPU6050 SDA / SCL | 8 / 9 |
| Platform | Mode button | 6 |
| Platform | E-stop button, normally open contact | 10 |
| Platform | Servo power switch (transistor circuit, high = on) | 11 |
| Platform | Mode LED | 7 |
| Glove | MPU6050 SDA / SCL | 8 / 9 |
| Glove | Calibration button | 5 |
| Glove | Vibration motor, through a 2N2222 transistor | 4 |

The servos have their own 6 V supply from the battery and a common ground with the board. The normally closed contact of the E-stop button is in the servo supply line. The parts are listed in A.4 and B.4 of the [Module Design Document](../module-design/Ondos%20Module%20Design.md).

### 1.2 Build on Windows

1. Install Visual Studio 2022 (or its Build Tools) with C++, CMake 3.25 or newer, [vcpkg](https://github.com/microsoft/vcpkg) and [Mosquitto](https://mosquitto.org/download/).
2. Set the environment variable `VCPKG_ROOT` to the vcpkg folder.
3. If Mosquitto runs as a Windows service, stop it and set it to manual start. Ondos starts its own broker on port 1883.
4. In the repository root:

   ```powershell
   cmake --preset windows-msvc
   cmake --build --preset windows-release
   ```

The first configure also builds the libraries. It can take 20 minutes or more; later ones are short. The programs are in `build/windows-msvc/bin/Release`.

### 1.3 Build on Linux

For Ubuntu 24.04 and Debian 12:

1. Install the packages:

   ```bash
   sudo apt install git curl zip unzip tar build-essential cmake ninja-build pkg-config \
     autoconf autoconf-archive automake libtool python3 mosquitto \
     xorg-dev libxinerama-dev libxcursor-dev libglu1-mesa-dev
   ```

2. Install vcpkg and set `VCPKG_ROOT` (add the `export` line to `~/.bashrc` to keep it):

   ```bash
   git clone https://github.com/microsoft/vcpkg ~/vcpkg
   ~/vcpkg/bootstrap-vcpkg.sh
   export VCPKG_ROOT=~/vcpkg
   ```

3. Stop the Mosquitto service. Ondos starts its own broker on port 1883.

   ```bash
   sudo systemctl disable --now mosquitto
   ```

4. Allow your user to use the serial port and the camera, then log out and in again:

   ```bash
   sudo usermod -aG dialout,video $USER
   ```

5. In the repository root:

   ```bash
   cmake --preset linux-gcc-release
   cmake --build --preset linux-gcc-release
   ```

The first configure also builds the libraries and takes about 20 minutes. The programs are in `build/linux-gcc-release/bin/Release`.

### 1.4 Load the firmware

Do this for new boards or after a firmware change. It needs [PlatformIO](https://platformio.org/install/cli).

1. Switch the servo power off.
2. Write the MAC addresses of both boards into [`ondos_pairing.h`](../../shared/firmware/include/ondos_pairing.h). With the boards that are already in the file, skip this step. After a change, load both boards again.
3. Connect the platform board and load it. Use the environment of the USB port that you will also use for playing:

   | Port on the board | Command in `tilting-platform/firmware` |
   | --- | --- |
   | UART (recommended) | `pio run -e esp32-s3-n16r8-uart -t upload` |
   | USB | `pio run -e esp32-s3-n16r8 -t upload` |

   The USB port stopped sending data several times in our tests; that is why we use the UART port.
4. Connect the glove board and run `pio run -t upload` in `glove-controller/firmware`.

### 1.5 Configure the station

1. Copy `shared/cpp/launcher/station.json` to `my_station.json` in the repository root.
2. Set these values in the copy:

   | Field | Value |
   | --- | --- |
   | `cpp_folder` | Windows: `build/windows-msvc/bin/Release`. Linux: `build/linux-gcc-release/bin/Release` |
   | `serial_port` | The port of the platform board, for example `COM3` or `/dev/ttyUSB0` |
   | `camera_index` | `0` for the first camera. If the picture is from the laptop's own camera, try `1`, then `2` |

Windows shows the port in the Device Manager under "Ports". On Linux, `ls /dev/ttyUSB* /dev/ttyACM*` lists it.

### 1.6 Set up the plate and the camera

1. Put each marker in its corner, seen from the front of the platform: ID 0 front left, 1 front right, 2 back right, 3 back left. The top of every printed marker points to the back.
2. Check the marker positions in [`vision_config.json`](../../vision/config/vision_config.json) against your plate. Wrong positions give wrong ball positions.
3. Fix the camera above the middle of the plate. It must not move while you play.
4. Use even light without reflections on the plate.

## Part 2: User manual

### 2.1 Start

The order matters: when the platform board starts, it takes the plate's position at that moment as level.

1. Connect the camera. Keep your hands away from the plate and switch the servo power on.
2. Connect the platform board to the laptop. The plate goes level; do not touch it for 3 seconds.
3. In the repository root, start the station:

   ```powershell
   build/windows-msvc/bin/Release/launcher.exe --config my_station.json
   ```

   ```bash
   build/linux-gcc-release/bin/Release/launcher --config my_station.json
   ```

4. The app opens. The terminal prints "station started" and names every program that failed.
5. For a glove game, switch the glove on.
6. Look at the **Status** panel. Before the first game it should show "camera OK", "calibrated", "markers 4/4" and, with the glove on, "Glove: connected".

### 2.2 Before the first game

1. Press **Calibrate camera** while the plate is level and empty of hands.
2. Open the **Camera** panel in the **View** menu: the ball must be marked. If it is not, set the `ball_` colour values, the exposure and the gain in the **Variables** panel. The start values are for a red ball.
3. Press **Read maze**. The **Maze** panel must show the same walls as the plate, and the exit.
4. For a glove game, hold your hand still in a comfortable position and press **Calibrate glove**. One short vibration means it is done. This position is now "level".

### 2.3 Play

1. Choose the mode, **Glove**, **AI** or **PID**, and press **Set mode**. A short press on the platform's mode button also changes it.
2. Put the ball on the plate and take your hand away.
3. To use another target, click a cell in the Maze panel.
4. Press **Start**. If the game does not start, the app shows the reason; see [Part 3](#part-3-problems).
5. The game ends when the ball stays on the target for a short time. To play again, press **New game**, then start again from step 1.

| Button | Use |
| --- | --- |
| Pause / Resume | Stops and continues the game |
| Stop | Ends the game |
| E-STOP | Levels the plate and locks it, at any time |

In AI mode the newest model is used until a setting of the AI or PID is changed; after that the saved model stays. Check `model_version` in the **Variables** panel. Another model chosen there is used from the next game.

The glove tells you what happens:

| Vibration | Meaning |
| --- | --- |
| One short | Calibrated |
| Two short | The ball does not move |
| Three short | The mode changed |
| One medium | The ball moves away from the exit |
| One long | The connection is lost |

### 2.4 Change the maze during a game

1. Reach into the plate. The game pauses by itself.
2. Move the walls or the exit marker and take your hand away.
3. Wait until the Status panel shows "Maze OK". The maze is read again when nothing has moved for 1.5 s.
4. Press **Resume**.

### 2.5 Emergency stop

| | E-STOP in the app | Red button on the platform |
| --- | --- | --- |
| Effect | The plate goes level and stays there | The servo power is cut, the plate is loose |
| End it | Press **Clear E-stop** | Turn the button until it releases, then press **Clear E-stop** |

Both end the game. **If anything looks dangerous, use the red button:** it works without the laptop.

### 2.6 The app

Open and close panels in the **View** menu; **Reset layout** puts them back.

| Panel | Shows |
| --- | --- |
| Game | Mode, game buttons, time |
| Status | Camera, glove, AI and maze state |
| Maze | The maze, ball, route and target |
| Camera | The camera picture |
| Twin | A 3D view of the plate |
| Plots | Live curves, for example the plate tilt |
| Variables | Settings that can change while the station runs |
| Log, TopicHealth | Messages between the programs, for finding problems |
| Replay | Plays a recorded game |

These settings are changed most often:

| Variable | Start value | Meaning |
| --- | --- | --- |
| `max_tilt_deg` | 12 | Largest plate tilt in degrees. Use a smaller value for a calmer game |
| `glove_gain` | 1.0 | Plate tilt for each degree of the hand |
| `glove_deadzone_deg` | 1.5 | Hand movement that is ignored |
| `vibration_intensity_pct` | 100 | Strength of the vibration |
| `exit_hold_frames` | 15 | Camera frames that the ball must stay on the target |

### 2.7 Replay a game

Every game is saved in `control-station/recordings`.

1. For a full replay, set `bridge`, `vision`, `auto_controller` and `game_manager` to `off` in a second copy of the configuration and start the station with it. With these programs running, their own data is shown in place of the recorded data.
2. Open the **Replay** panel, choose a recording and a speed, and press **Play**.
3. Click or drag on the timeline to go to another moment.

### 2.8 Switch off

1. End the game with **Stop**.
2. Close the app. If a game still runs, it asks first. All programs of the station stop with it.
3. Switch the servo power off, then the glove.
4. Disconnect the USB cables.

If the connection to the laptop is lost during a glove game, the plate keeps following the hand. In every other case it goes level; one short press on the platform's mode button lets it follow the glove again. The press is also needed after a [fault](#platform-faults). The E-STOP in the app does not reach the plate then: use the red button. Keep your hands away from the plate when you connect the cable again.

## Part 3: Problems

Every program writes a log in `logs/`, for example `logs/vision.log`.

### The station does not start

| Message or problem | What to do |
| --- | --- |
| "a broker already runs on port 1883" | Stop the Mosquitto service, or close the station that is still running |
| "start the launcher from the repository root" | Change to the repository root and start again |
| A file "is missing" | Build again and check `cpp_folder` |
| The app shows "Platform not connected" | Check the USB cable and `serial_port`. On Linux, check the `dialout` group. The firmware must match the port, see [1.4](#14-load-the-firmware) |

### Start is refused

| Reason | What to do |
| --- | --- |
| "playfield not clear" | Take your hand away. If it stays, press **Read maze** |
| "ball not visible" | Put the ball on the plate, away from walls and reflections; check its colour values |
| "ball not in the start cell" | The cell of the ball is not known. Do the same as for "ball not visible" |
| "no fresh platform/state" | The platform sends no data: check the USB cable. If that does not help, restart the board, see [Platform faults](#platform-faults) |
| "platform in e-stop" | Release the red button and press **Clear E-stop** |
| "fault: ..." | See the next table |
| "no fresh valid route for the current maze" | Press **Read maze** and check that a way leads to the target |
| "glove not connected" | Switch the glove on, or charge it |

### A button is grey

Each button works only in some states of the game:

| Button | Works |
| --- | --- |
| Set mode, Calibrate camera, choosing a target | Before the game. After a game, press **New game** first |
| Start | Before the game, when the maze is read |
| Read maze, Calibrate glove | Before the game and while it is paused |
| New game | After a game |

After an emergency stop, press **Clear E-stop** first.

### Platform faults

| Fault | What to do |
| --- | --- |
| `imu` | Check the cable of the plate's sensor. The board tries the sensor again every second and the fault ends by itself. If it stays, restart the board (below) |
| `motor` | The plate did not go level after an emergency stop. Check the servo power and cables, and that the plate moves freely. Then restart the board |
| `calibration` | The board has not measured the level position yet. Switch the servo power on, release the red button and do not touch the plate |
| `watchdog` | The board was too slow for a moment. It ends by itself; if it comes back, restart the board |

To restart the board, leave the servo power on, keep your hands away from the plate and press the reset button on the board. Do not touch the plate for 3 seconds.

### The maze is not read

| Status | What to do |
| --- | --- |
| `markers_hidden` | All four markers must be visible and clean |
| `plate_not_level` | Wait until the plate is level (tilted less than 2.5°). If it stays tilted, check the strings and the servos |
| `exit_hidden` | Take the ball or your hand off the exit marker; check the `exit_` colour values |
| `scan_differs`, `scan_invalid` | Push the walls fully into place, avoid shadows, press **Read maze** |
| "No path to the exit" | Open a wall, or choose another target |

### The game runs badly

| Problem | What to do |
| --- | --- |
| The plate is level in the app but tilted in reality | Restart the board, see [Platform faults](#platform-faults) |
| The plate does not move | Check the main switch, the battery and the servo cables |
| The glove tilts the plate when the hand is level | Calibrate the glove again |
| The ball is lost often | More even light; set the exposure, the gain and the `ball_` colour values |
| The camera moved | Press **Stop** if a game runs, then **New game**. When the plate is level, press **Calibrate camera** |

## Open points of this draft

- The circuit of the servo power (switch, transistors, regulators, fuse) needs a drawing.
- Not checked on the platform yet, for when the USB cable was out and is back: the tilt limit is set again, and an E-STOP pressed in the app in the meantime is sent first.
- Paths and folder names change with the final cleanup (#339).
- Not checked on the platform yet: the new press on the mode button after a fault without the laptop.
- The marker positions of the final plate are not in `vision_config.json` yet (#444).
- The final AI model and its `max_tilt_deg` are decided after the platform games of #470.
