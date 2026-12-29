# Roadmap

Ideas for shK4-IQ, in suggested order. Size is a rough guess: S is small, M is a feature like the noise blanker, L is
one like the CW skimmer.

## 1. A better front panel

Today four rows of controls sit above the spectrum, and most are set once and left alone.

- [x] **New header (M):** a panel for each VFO with large frequency digits, mode, filter, a moving S-meter and a clear
      TX light
- [x] **Connection out of the way (S):** host, ports and password in a window; one status dot
- [x] **Connect at start (S)**, if wanted
- [x] **Display settings in a popover (S):** FFT, speed, average, floor and range behind one button
- [x] **One audio strip (S):** receiver, volume, mute, noise blankers and noise reduction
- [x] **Waterfall color themes (S)**
- [x] **App icon and full-screen layout (S)**

## 2. Operate from the spectrum

These send commands to the radio, so each is checked against the K4 manual, and none acts while transmitting.

- [x] **Tune with the wheel (S)** over a frequency digit
- [x] **Tune with the wheel over the spectrum (S)**, in the radio's own step
- [x] **SUB button (S):** sub receiver and its panadapter together
- [x] **Band buttons (S):** each returns to the last frequency used there
- [x] **VFO kept in the middle (S)**, with the waterfall's history sliding along
- [x] **Frequency memories (S):** with name, mode and filter, marked on the spectrum
- [x] **Sync with the K4 (M)**, in place of Follow K4: change the mode and the filter's width and shift in the app and the
      radio follows, as well as the other way round
- [x] **Snap to signal (S):** a click near a CW signal lands exactly on it
- [x] **Drag the filter edges (M)** to change the K4's width and shift
- [x] **Mode, A/B, split and RIT controls (M)**
- [x] **Radio settings (S-M):** the K4's preamp, attenuator, AGC, antennas and power
- [x] **Band plan strip (S)** under the frequency scale: CW, digital and voice segments
- [x] **Peak hold and time marks on the waterfall (S)**

## 3. Better listening

- [x] **Audio recording (M):** what is heard, and if wanted the same without noise reduction, to compare them
- [x] **I/Q recording and playback (M):** go back over a band opening, or test the skimmer on it
- [x] **Instant replay (S):** the last minutes are always kept, to go back to a missed call without having recorded
- [x] **Notch filters (M):** automatic for carriers, and manual ones placed on the spectrum
- [x] **CW peak filter (S)**, following the received pitch
- [x] **MAIN and SUB together (M)**, one in each ear
- [x] **Remembered noise reduction for each kind of mode (S):** for example DeepFilter for voice, Spectral for CW
- [x] **Equalizer and squelch (M):** parametric, over the live audio levels, and remembered for each kind of mode
- [x] **Audio spectrum (S):** what is heard by pitch, with the filter's edges, notches and the CW peak
- [x] **CW and voice messages (M):** the first feature that transmits, only once allowed, with Stop and Esc
- [x] **Diversity (M):** MAIN and SUB on separate antennas as one signal, and a null for local noise
- [x] **Voice to text (L):** the text of SSB contacts, worked out on this computer
- [x] **Clear frequency finder (M):** where there is room to call CQ, from what was heard across the span

## 4. Skimmer and spots

- [x] **Spot filters (M):** by band, mode, callsign, spotter, and where the spotter is
- [x] **Alerts (M):** a sound and a banner for chosen calls, prefixes or parks
- [x] **Notifications while the app is in the background (S)**, once it is signed
- [x] **Highlight what is needed (L):** new country, band or mode, from QLog or an exported log
- [x] **Who hears me (S):** Reverse Beacon reports of your own call, with the best from each continent
- [x] **Decoded text for the station being listened to (S)**, in a line under the spectrum
- [x] **RTTY and FT8 decoding across the span (L)**, with FT4, and a skimmer that runs with its list hidden
- [x] **Pileup helper (M):** whom a CW station in split answers, where they were, and where to call next
- [x] **PSK31 decoding (M)** in the skimmer, beside RTTY and FT8
- [x] **PSK Reporter (M):** who hears your FT8, FT4 and PSK31, on the map too; and, only if turned on, reporting what
      the skimmer hears

## 5. Propagation

- [x] **Band activity over time (M):** the last hours of each band in a strip, to spot an opening that was missed
- [x] **Beacon monitor (M):** follow the NCDXF beacons on their schedule, and show which parts of the world are heard on
      each band
- [x] **Spot map (M-L):** cluster spots and the stations that hear you on a world map, with the day and night line

## 6. Sharing it

- [x] **Ready-to-run Mac app (M):** libraries and their licenses bundled, then signed and notarized with
      AA5SH's Apple Developer account
- [x] **Support for macOS before 27 (M)**: 13.3 and later on Apple silicon
- [x] **Windows app (M)**, built and tested on GitHub
- [x] **Linux app (M)**, built and tested on GitHub like the Windows one; it has not been tried with a K4 yet
- [x] **Connection history (M):** two hours of ping, lost frames, audio underruns and processing time, with export
- [x] **Screenshots and a quick start in the README (S)**, before making the repository public

## Still to confirm on the air

- Band activity over an evening: that an opening stands out, and local noise does not hide it
- The beacon monitor on real beacons, and stepping through the bands and back
- PSK31 on real signals
- Voice text over an evening, and how fast it is on Windows and Linux computers
- PSK Reporter: publishing what the skimmer hears, as seen on pskreporter.info
- The pileup helper on a real pileup
- The squelch on weak voices and in a crowded band
- WNB on real impulse noise
- Automatic notch on a real carrier or tuner-upper
- DeepFilter on weak live voices
