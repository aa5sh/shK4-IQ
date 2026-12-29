# shK4-IQ

A Mac and Windows panadapter, receiver and skimmer for the Elecraft K4. It takes live I/Q straight from the radio, through
[K4-IQ](https://github.com/worldwidedx/K4-IQ), and stays in step with it over CAT.

![An 80 meter evening: a voice on 3.860 MHz with noise reduction on](docs/images/voice.png)

- **See the band:** spectrum and waterfall for both receivers, in S units, with clicks that land exactly on a signal
- **Hear it better:** seven noise reduction methods, two noise blankers, automatic and manual notches, a CW peak filter
- **Run the radio:** tuning, bands, mode, filter, A/B, split, RIT and XIT, kept in sync with the K4's own controls
- **Find stations:** a skimmer that decodes the CW, RTTY, PSK31, FT8 and FT4 in the span, DX clusters, Parks on the Air, alerts, a
  feed for your logger, and a list of who hears you
- **Record the whole span** and play it back later, tuning around as if it were live

This is an independent project, not affiliated with Elecraft. What is planned is in the [roadmap](ROADMAP.md).

## Quick start

You need:

- a K4 with [K4-IQ](https://github.com/worldwidedx/K4-IQ) installed. Its own README says which radios it supports.
- an Apple silicon Mac with macOS 13.3 or later (version 0.14.0 needs 27.2), or a 64-bit Windows 10 or 11 PC, on the
  same network as the radio, preferably both by cable. The Windows version is new and less tested.

**1. Get the app.** If there is a disk image under [Releases](https://github.com/aa5sh/shK4-IQ/releases), open it and drag
shK4-IQ to Applications. On Windows, unpack the zip file and run `shK4-IQ.exe` in it. It is not signed, so Windows may
warn about an unknown publisher. If there is nothing for your system, [build it](#build).

**2. Set up the K4.** Under **Fn → IQ**:

1. In **Setup → Access / Password**, set a password. Note the Ethernet address shown there. On Wi-Fi,
   use the K4's Wi-Fi address instead.
2. Back on the main IQ screen, choose **MAIN**, **192 kS/s** and **24 bit**. 24 bit matters: in 16 bit, strong signals
   can overload the stream and show up as ghosts elsewhere on the band.
3. Tap **Enable stream**. To have it on whenever the radio starts, turn on **Setup → Stream at boot** and tap **Apply**.

**3. Connect.** Close any other I/Q viewer, since the radio accepts one at a time. In the app, click **Setup…**, enter the
radio's address and the password, and click **Connect**. When macOS asks about devices on your local network, allow it.
Tick **Connect when the app opens** to skip this step from now on.

**4. Listen.** Choose **MAIN** at the left of the audio strip, raise the volume next to it, and turn down the K4's own AF
gain. Then double-click a signal to tune there: a dotted green line shows where you will land. On a noisy voice, try
**RNNoise** under **NR** with the slider at about a quarter.

**5. Find stations.** Click **Skimmer**. After some seconds callsigns appear above their signals. Double-click one to
tune to it.

![The skimmer naming the stations of a simulated band](docs/images/cw-skimmer.png)

*The skimmer on a simulated band. Cyan calls are in the Super Check Partial database.*

### If something is wrong

| What you see | What to do |
| --- | --- |
| It does not connect | Check that K4-IQ says **Ready**, that no other viewer is connected, and the address. In System Settings → Privacy & Security → Local Network, shK4-IQ must be on |
| **OVERLOAD** above the spectrum, or ghosts of strong signals | Set K4-IQ to **24 bit** and tap **Apply** |
| SUB shows only flat noise | Click **SUB** in the app, which turns on the K4's sub receiver and its panadapter. K4-IQ needs both, and **Both** as its receivers |
| No sound | Check **Mute**, the volume, that the strip does not say **Audio off**, and **Sound output** under **Setup…** |
| A spectrum but no frequency or S units | CAT is off. Tick **Read and tune the VFOs (CAT)** in **Setup…**, port 9200 |

## Use

- **Wheel over the spectrum or waterfall** tunes that receiver's VFO in the K4's own tuning step, shown in its panel.
- **Zoom +** and **Zoom −** (⌘+ and ⌘−, Ctrl on Windows and Linux) zoom both receivers around where you listen. Pinch or
  ⌘ + wheel zooms one of them around the pointer. **Span** goes straight to 5, 10, 25, 50 or 100 kHz (⌘1 to ⌘5). Drag or horizontal scroll pans, **Full span** (⌘0) resets.
- **Double-click a VFO digit** to round the displayed frequency to the nearest kHz. Half a kHz rounds up.
- **Wheel over a frequency digit** to tune that digit. Hold **Shift** to clear lower digits and move to the next
  boundary in the direction you scroll. Click a VFO's panel to choose which one the **band buttons**
  move. Each button returns to where that VFO last was on the band.
- Double-click tunes the K4 (VFO A on MAIN, VFO B on SUB). It is refused during transmit. In CW, SSB and AM it lands
  exactly on the signal under the pointer, and a dotted green line shows beforehand where that is. In SSB click anywhere
  on the voice: the app finds its edge and picks the round kHz if one is close. Without a clear signal, or with Option
  (Alt) held, it tunes to where the pointer is. **Snap clicks to signals** under **Display** turns this off.
- **Center** (⇧⌘V) keeps each VFO in the middle of its spectrum. As you tune, the spectrum and the waterfall slide past
  with their history, so a signal stays one straight line. Near the end of the span the part that the K4 does not send
  stays dark. Dragging looks aside until you tune again.
- Levels read in S units (S9 = -73 dBm, 6 dB per unit). The app matches the I/Q level to the K4's S-meter over CAT a
  second or so after connecting, for each receiver. Without CAT the scale is relative dB. Each point covers one FFT
  bin, so noise reads lower on the spectrum than on the S-meter, which adds up the whole filter.
- **OVERLOAD** above a spectrum means that K4-IQ is clipping the samples, which puts ghosts of strong signals elsewhere
  in the span. On the K4, under **Fn → IQ**, set **Sample format** to **24 bit** and tap **Apply**. That leaves 18 dB more
  room and takes 9.2 instead of 6.1 Mbps per receiver at 192 kS/s. **16-bit gain** at **Low** also works, without the
  extra traffic.
- The strip under the frequencies shows where CW, digital modes and phone are found in the US. Phone starts where the
  FCC's rules let it; the digital segments follow the ARRL band plan and the usual FT8 and FT4 frequencies. It shows how
  the bands are used, not what your license allows. **Band plan (US)** under **Display** turns it off.
- **Keep the span inside the band** under **Display** moves the middle of the K4's own panadapter over CAT, so that little of
  the span is spent outside the band. At 384 kS/s all of 20 m is shown at once. On a band wider than the span, it stops at
  the band's edge. K4-IQ must be set to **Pan center**, as it is at first. It is off until you tick it.
- UTC times stand beside the waterfall, and pointing at it shows when that signal was heard. In a recording they are the
  times it was made. **Times on the waterfall** under **Display** turns them off.
- **Peak hold** under **Display** adds a line at the highest level each frequency has reached, for 5 or 30 seconds or
  until you press **Clear peaks**. It starts over when the span moves.
- **Display** has the waterfall colors, FFT size, speed and levels.
- In the menu bar, **Display → Spectrum and Waterfall** adjusts the share of each receiver's display used by the
  spectrum, from 20% to 80%. The default is 40%. Choose **MAIN and SUB side by side** to put the receivers next
  to each other. Both preferences are remembered.
- **Display → Save Waterfall** saves a PNG of MAIN or SUB, including the spectrum and any visible station labels.
  The image freezes before the file picker opens. The footer shows the newest row's UTC time when known, the visible
  frequency range and the VFO frequency when available. During playback the signal time comes from the recording.
  PNG text fields store `Receiver`, `CapturedUTC`, `SignalUTC`, `LowHz`, `HighHz` and `VFOHz` when available.
- **Buttons at the Top** in the Display menu chooses which buttons the top row has; right-clicking an empty part of the row
  opens the same list. At first **List**, **Spots…**, **Heard by**, **Find clear**, **Activity**, **Map**, **Beacons**,
  **Memories** and **Messages** are left out. All of them are in the Display menu, with their shortcuts.
- **Full screen** (⌃⌘F, or the green button) leaves just the VFOs and the spectrum. **Controls** (⇧⌘C) brings the band
  buttons, audio strip and status bar back, or hides them in a window too.
- **SUB** turns on the K4's sub receiver together with its panadapter, which K4-IQ needs to stream it. If SUB shows only
  flat noise, one of the two is off.
- **Connect when the app opens** is under **Setup…**. It saves the password in the system keychain.
  Uncheck **Remember the password** to remove the saved password for the address shown and turn off automatic connection.

### Saved K4 connections

In **Setup…**, enter the address, I/Q port and CAT settings, then click **Save as…** and give the radio a name.
Repeat for another K4, or use the same name and confirm to update it. To switch radios, disconnect, select a saved
connection, check the settings and click **Connect**. The selector is disabled during a connection.

- Switching profiles clears the password field and turns off **Connect when the app opens**. Enable it again
  for the radio you want at startup. Profiles never contain passwords. When **Remember the password** is on,
  the system keychain supplies the password for that address. Profiles sharing an address share that credential.
- **Delete…** removes the selected profile. It leaves the current fields, keychain password and certificate trust
  settings intact. Sound and display preferences apply across connections.

### Keyboard shortcuts

Choose **Display → Keyboard Shortcuts…**. Click a shortcut cell and press a modifier combination or a function key.
You can add an alternate for menu commands, including **Browse Recordings…** and **Connection Setup…**.
Clear a shortcut to disable it. **OK** checks for conflicts and applies your changes. **Restore Defaults** followed
by **OK** returns to the shortcuts in this guide. **Escape** stays reserved for stopping a transmission.

### How the app follows the K4

Each time CAT connects, the app enables **AI5** for its own connection and reads the current radio settings once.
Changes from the front panel, this app and other CAT clients then arrive as they happen. The app also requests
automatic high-resolution S-meter updates. A quiet band does not trigger repeated state requests. Look for
**CAT connected · AI5** in the status bar. If the radio does not confirm AI5 and report its frequency and transmit
state, the app keeps CAT controls offline and retries.

## Diagnostics

Open **Display → Diagnostics…** (⇧⌘I on Mac, Ctrl+Shift+I on Windows or Linux). **Now** has the current readings, and
**History** the last two hours. The two graphs under **Now** show up to a minute of I/Q throughput and average processing time per frame, each on its own scale.

- **Dropped frames** and **Clipped samples** count from Connect, across automatic reconnects. Stream uptime starts
  over when the stream resumes.
- **CAT ping / jitter** shows the latest round trip to the K4 and the smoothed absolute change between successive
  round trips, both in milliseconds. While CAT is connected, the app sends a short `K4;` identification request
  once a second, also with the window closed. This includes the radio’s response time. Jitter appears after two replies
  and resets on disconnect. A reply that comes late counts in full, so a stall shows as a high ping.
- **DSP time** includes spectrum and audio processing on the I/Q thread. The skimmer runs separately. **CW signals /
  waiting** compares signals being decoded with candidates waiting for a decoder.
- **Audio underruns** count how often playback ran dry since the app opened. Transmit pauses can cause these too.
- **File growth** combines I/Q and audio recorder writes. Queue sizes include the memory held by pending writes.
  Replay history shows the live buffer only. A replay or save can temporarily hold extra data.
- **Copy report** and **Export report…** capture the displayed readings and the history's figures and events with a UTC timestamp, operating system, CPU
  architecture, app and Qt versions. They omit addresses, passwords, callsigns, frequencies, filenames and decoded
  text. Nothing in the report is sent automatically.

### Connection history

For trouble that comes and goes, open **History** after it happened. The app records once a second while it is connected
or playing, whether or not the window is open, and keeps two hours until it is closed. Choose **5 min**, **30 min** or
**2 h**, and point at the graph for the figures of a moment.

- **Ping and jitter** show the worst of each step (2, 6 or 20 seconds), so a short spike stays visible over two hours.
- **Lost I/Q frames** are gaps in the stream's numbering that the K4 did not announce. TCP repeats lost network packets,
  so those show up as ping and jitter instead.
- **Underruns** (red) mark where the sound ran dry while I/Q was due. Small gray marks are pauses to be expected: while
  transmitting, with playback paused or without a connection. Telling them apart while transmitting needs CAT.
- **Processing** has the average and the slowest frame. High values just before an underrun point to this computer;
  a high ping or lost frames point to the network.
- Vertical lines, and the list below, are connects, disconnects and lost connections, of I/Q and of CAT.
- **Export history…** saves every second of the time chosen, with the events, as a CSV table for a spreadsheet. Like the
  report it has measurements and UTC times only.

## Updates

Use **Help → Check for Updates…** to compare your version with the latest stable release on GitHub.
**Check for Updates Automatically** is off by default. Enable it to check on startup and while the app is open,
at most once per 24 hours. Automatic checks announce each newer version once. Manual checks are always available.
The check contacts GitHub without sending settings, reports or radio data. **View release** opens the release
page in your browser. You choose whether to download and install it.

## Listen

Choose MAIN, SUB or both at the left of the audio strip. Turn the K4's own AF gain down, since the PC audio arrives a
little later.

- **MAIN + SUB** plays MAIN in the left ear and SUB in the right, for example the DX and the callers in split. The radio's
  SUB must be on. Each uses its own mode, filter and NR. The menus in the strip are for the VFO you clicked last. With
  only one receiver streaming, it plays in both ears.

- **Sync K4** uses the radio's VFO, RIT, mode and filter, and works both ways: change the mode, filter width or shift
  here and the K4 follows, or change them on the K4 and the app follows. Turn it off to click anywhere in the spectrum
  and listen there, with a mode and width of the app's own, without touching the radio.
- **A/B** swaps the VFOs and **A→B** copies A to B, both with mode and filter. **Split** receives on A and transmits on
  B. **RIT** and the offset act on the chosen VFO. **XIT** uses the offset of the VFO the K4 transmits on. In split or
  with XIT, a dashed red **TX** line marks the transmit frequency on the spectrum.
- The mode and width shown on each VFO are menus as well. On the spectrum, drag an edge of the filter to widen or narrow
  it, or its top to shift it. Zoom in first if the filter is only a few pixels wide.
- **NB** cuts clicks, sparks and power-line noise out of the I/Q before filtering. The status bar shows how much is
  being muted. Turn the level down if strong signals start to sound rough.
- **WNB** is the stronger blanker. It finds pulses across the whole span even under strong
  signals, and rebuilds the damaged samples instead of muting them. It also clears pulse streaks from the waterfall.
  With WNB on, NB is rarely needed.
- **Notch** finds steady carriers and whistles in SSB and AM within two seconds and removes them. When you tune,
  it keeps whistles in the passband and releases the others immediately. It protects the AM carrier.
- **Manual notches:** right-click or Shift-click a signal on the spectrum. Right-click a notch to change its width or
  remove it. They stay on their radio frequency when you tune, and are kept until you remove them.
- **Peak** lifts a CW station out of the noise and follows its pitch, within 250 Hz of where you are tuned by default.
- **NR** methods can be switched while listening. The method and its strength are remembered separately for voice, CW, data,
  and AM and FM, and change over with the mode:

| Method | Good for | Notes |
| --- | --- | --- |
| Spectral (LSA) | Voice and CW | Written for this app: log-spectral amplitude estimator |
| RNNoise | Voice | Neural. Removes CW, so the app bypasses it in CW |
| DFNR (DeepFilterNet3) | Voice | Formerly DeepFilter. Best on strong stations. Bypassed in CW. About 7% of a CPU core. See Build for availability. |
| NNR Standard | Voice and CW | WDSP neural noise reduction with separate speech and Morse models. Start here for lower CPU use. |
| NNR Premium | Voice and CW | Uses a larger speech model and more frequent updates for Morse. |
| MNR (Wiener) | Voice | Tracks background noise over about a quarter second. Adds 21 ms of delay. |
| SpecBleach | Voice and CW | Gentler. Built only if FFTW is installed (`brew install fftw`) |

For **DFNR (DeepFilterNet3)**, the strength slider gives way to two controls. The **dB** field limits noise
attenuation. Start at 40 dB, try 20–30 dB if weak words disappear, or set it to zero to bypass DFNR.
**β** controls extra filtering after the neural network. Start at 0.00 and try 0.05–0.15 for lingering noise.
The maximum is 0.30. The app remembers both values by mode group and converts a previously selected
DeepFilter strength to the nearest dB. The model runs locally.

For **MNR (Wiener)**, try 50% strength and adjust by ear. The slider sets the maximum attenuation from 0 to 26 dB.
MNR uses the same filter on every platform and needs no model download. It can treat sustained tones as noise,
so try NNR's dedicated Morse models for CW.

For **NNR**, choose the method once in voice and again in CW if you want it in both. Each receiver loads its own
model in the background. SSB, AM and FM use speech, CW and CW reverse use Morse, and data modes bypass NNR.
All four models are included and run offline. Higher strength lets the model attenuate noise more deeply.
NNR adds about 73 ms of delay for voice, 51 ms for Standard CW and 43 ms for Premium CW.

The neural methods can mistake a real off-air voice for noise. A safeguard watches them in narrow bands and restores
what clearly stands above the noise. Voice loudness is matched across all methods.

### Custom receive filters

Open **Filters → Edit presets…** on the audio strip. There are four named slots each for SSB, CW, DATA, AM and FM.
USB and LSB share slots, as do CW and CW reverse, and DATA and DATA reverse. The app remembers the slots between sessions.

1. Enter a name and width, or choose **Use current** to copy the filter that was active when you opened the editor.
2. Leave center pitch on **Auto** for the normal mode setting, or enter a pitch in Hz. Enter zero to restore Auto.
   AM and FM stay centered on the carrier. Values round to 10 Hz.
3. Click **Save**. To apply a preset, choose its name from **Filters**. To delete one, clear its row and save.

**Reset** restores the usual width and center for the current mode. Use **Display → Keyboard Shortcuts…** to assign
keys to **Receive filter 1** through **Receive filter 4** and **Reset receive filter**. The same key recalls the
corresponding slot for the current mode.

- With **Sync K4** on and CAT connected, presets use the receiver controlled by the audio strip. The K4 reports
  the resulting width and shift. Presets never change the mode or dial frequency.
- With sync off, the preset applies to local listening. Choosing an ordinary width returns to the normal local pitch.
- During playback, presets change only playback tuning. Choose **As recorded** to restore the recorded settings.

### Advanced DSP

Open **DSP…** on the audio strip or **Display → Advanced DSP…**. The app remembers your last adjustments
separately for voice (USB/LSB), CW/CW-R, DATA/DATA-R and AM/FM. In **Sync K4**, changing mode on the radio
recalls that group's settings. MAIN and SUB use their own mode groups. Receivers in the same group share
adjustments, and diversity uses MAIN's group for both antennas.

Use **Save as…** to name the current setup, for example *Weak DX* or *CW Contest*. Select a name and click
**Load** to recall it. Edits take effect immediately and leave the saved copy intact. Save under the same name
to replace it. **Delete** removes the saved copy and keeps your current adjustments.

A profile includes NR and its strength, DFNR limit and beta, NB and WNB switches and levels, Auto Notch,
CW Peak, equalizer bands and switch, squelch and the eight controls below. Set the switches on the audio strip.
Loading a profile leaves tuning, receive filter presets, manual notches, volume and K4 settings alone.
On upgrade, each group starts with your previous shared blanker, notch, peak and advanced settings.

#### Compare two DSP setups

1. Click **Start A/B** to keep your current settings on A and start editing a copy on B.
2. Adjust B on the audio strip or in the DSP panel, or load a saved profile. For example, try two NR methods
   on the same weak station. **Switch to A** and **Switch to B** let you listen back and forth, retaining
   edits on each side. The audio strip shows the active side.
3. Choose **Keep A** or **Keep B** to finish and discard the other temporary setup. Use **Save as…** on
   either side before finishing if you want to keep both as named profiles.

Each mode group has its own comparison. Closing the panel or changing modes keeps both sides available.
Restarting the app retains only the active settings for each group. DSP comparison leaves the K4's VFOs alone.

| Control | Default | What to try |
| --- | --- | --- |
| Audio AGC hang / release | 250 / 500 ms | Shorten hang to hear a weak reply sooner. Lengthen release if the noise pumps between words. |
| NB tail | 50 µs | Increase if clicks get through, then back off if speech breaks up. WNB is independent. |
| Auto Notch width / threshold | 30 Hz per stage / 10 dB | Widen for drifting whistles. Raise the threshold to target only prominent steady tones. |
| CW Peak width / tracking | 110 Hz per stage / ±250 Hz | Narrow the search range to avoid following a nearby station. Widen the filter if the keying rings. |
| CW Peak background | 20% | Increase to hear more of the surrounding passband. At 100% the original audio passes through. |

**Listen with defaults** temporarily compares these eight settings with their original values. Uncheck it or close
the panel to return to your adjustments. **Restore Defaults** replaces all eight values and leaves the audio strip
selections alone.

### Equalizer and squelch

**EQ** switches a five-band parametric equalizer on and off, and **Adjust** (⇧⌘E) opens it. The bars behind the curve are
the levels of what you hear, in sixths of an octave, with short lines at recent peaks. The gray outline is the sound before
the equalizer.

- Drag a numbered handle to set its frequency and gain, up to 18 dB either way. The wheel over it sets how wide it is, and
  a double-click sets its gain to 0. The fields below do the same, and make a band a peak, a shelf or a cut.
- **Presets** has starting points such as **Clearer voice** and **Less hiss**. They replace all five bands.
- Nothing outside the receive filter can be lifted. Widen the filter for more bass or treble.

**SQL** is the squelch. It opens when the signal in the filter is so many dB over the noise beside it, so it needs no new
setting when the band noise changes. The slider sets how many, and the equalizer window shows the level now. Raise it if
noise opens it, lower it if weak stations are cut off. While it is on, the sound arrives 30 ms later, so that the first
syllable or dit is not lost.

Voice, CW, data, and AM and FM each keep their own equalizer and squelch, as with NR.

### Audio spectrum

**Audio spectrum** (⇧⌘U) on the audio strip shows what you hear by pitch, after noise reduction and the equalizer. The thin
line holds recent peaks, and the volume does not change either. Drag its title to dock it elsewhere or let it float.

- White lines with their pitch are the edges of the receive filter, and what it removes is shaded. They follow the filter
  as you drag it on the panadapter or change it on the K4. In CW they lie around your sidetone pitch.
- Orange bands are the notches you placed, as wide as they are. Dashed orange lines are carriers that **Notch** found, and
  the blue triangle is the signal that **Peak** follows. The line below lists their pitches.
- Point at it to read a frequency and its level. The trace turns gray while the squelch is closed.
- With **MAIN + SUB** it shows the receiver that the menus of the strip are for. In FM the filter and notches act before the
  detector, so they have no pitch and are not drawn.

### Two antennas: diversity

With separate antennas on MAIN and SUB, choose **Diversity** as the receiver to listen to. Turn on **SUB** and press **A→B**
first, as both must be on the same frequency. This needs a K4 with the second receiver.

- The app lines up the two receivers by what they both hear, which takes a second or so. Until then you hear MAIN alone.
- It then turns and weights each for the best signal over the noise, so a fade on one antenna is filled by the other. Noise
  that both antennas hear beside the filter is cancelled as far as it comes from one place.
- **Null** cancels one thing, such as a local buzz or a carrier. Press it while only that is heard, and it listens for 0.7
  seconds and then holds. It ends when you press it again or tune.
- The status bar shows how much each antenna gives, or how deep the null is. The mode, filter, NR, equalizer and squelch are
  those of MAIN even when VFO B is selected for tuning.

To hear the antennas separately, one in each ear, choose **MAIN + SUB** instead.

## Radio settings

Beside the digits of each VFO are the K4's own settings. They show what the K4 reports, also when you change something on
the radio; click one to choose another value. If the window is too narrow for them, **Radio ▾** has the same menus.

- **Pre** and **Att**, the preamp and attenuator, act before the I/Q leaves the K4, so they change the spectrum and the
  audio of this app too. The 30 dB preamp is there from 12 m up.
- **AGC** is that of the K4's own audio; this app has its own. The K4 may refuse **Off** while its noise reduction or
  automatic notch is on, and strong signals can then be very loud in its speaker and headphones.
- **RX** is the receive antenna, by the name you gave it in the K4. ANT1 to ANT3 are offered if the K4 has the ATU, and
  the antenna choices are for HF and 6 m.
- **TX**, the transmit antenna, and the power are on the VFO that transmits: B in split, otherwise A. With an amplifier,
  mind that this is the power that drives it. A transverter's milliwatts are set on the radio.
- Nothing is changed while the K4 transmits.

## Memories

**Memories** (⇧⌘Y) lists frequencies to come back to, such as nets and skeds. **Store** (⌘D, also while the list is
closed) remembers the frequency, mode and filter of the chosen VFO. Double-click a memory, or press **Recall**, to tune
the chosen VFO to it. This does not transmit.

- Memories are marked ★ on the spectrum. Double-clicking a mark there tunes to its frequency only, and leaves mode and
  filter as they are.
- They are kept by this app on this computer, apart from the K4's own memories. RIT, XIT and split are not stored.
- Storing the same frequency and mode again renews the filter and keeps the name. **Undo** puts back the one last removed.

## Band activity

**Activity** (⇧⌘A) shows when signals came up on the band over the last hours, to spot an opening you missed. Time runs to
the right and frequency up. The brighter a line, the stronger the signal was; the bars above show how much of the band
was in use, and the text beside the menus names the busiest time.

- It remembers the last 24 hours of each band, minute by minute, while the app is connected, also with the strip closed.
  What it did not hear is black: other bands, frequencies outside the span, and the time the app was closed.
- Choose **Band of the VFO** or one band, and from 1 to 24 hours. Point at a line for its frequency, time and level.
  Double-click to tune the chosen VFO there; the mode stays as it is.
- Levels are dB over the noise at that moment, so a quiet band and a noisy one compare fairly. Steady carriers and local
  noise with a tone count as signals too.
- Recordings and replays are left out. The history is saved every few minutes and when the app closes.

## Spot map

**Spot Map** (⇧⌘G) in the Display menu puts the spots of the last half hour or so on a map of the world, with day and night.
It takes them from the sources under **Spots…**, and its filter applies.

- A dot is a spotted station, in the color of its band. A pink ring marks one that you need, if you have chosen a log.
  Point at a dot for the details, with the distance and beam heading; double-click to tune the chosen VFO to it. The mode
  stays as it is.
- A diamond is a station that reported hearing you in the last hour, with the short path to it. That needs a Reverse
  Beacon source.
- The wheel zooms around the pointer and dragging moves the map. Double-click an empty place to see the whole world.
- Type your grid **locator**, such as FN31, for exact paths and headings. Otherwise your place is guessed from your callsign.
- Stations stand in the middle of their country, or of their call district in the US, Canada, Australia and Asiatic
  Russia. The real place may be far from it, above all for US stations that have moved and kept their callsign.

## Beacons

**Beacons** (⇧⌘B) shows which parts of the world you hear. The 18 beacons of the
[NCDXF/IARU project](https://www.ncdxf.org/beacon/) take turns on 14.100, 18.110, 21.150, 24.930 and 28.200 MHz, 10 seconds
each, day and night. The app knows from the clock whose turn it is and listens for the Morse of that callsign.

- It listens while the list is open, wherever a beacon frequency is in the span of MAIN or SUB; the VFO can be elsewhere on
  the band. All 18 beacons take three minutes.
- Each beacon sends its callsign and a dash with 100 W, then dashes with 10, 1 and 0.1 W. The list shows the least power
  that you heard: **1 W** is a much better path than **100 W**, and **weak** means the callsign only. A – was listened to but
  not heard. Results stay for 20 minutes; point at one for its time and level.
- **Step through the bands** is off unless you turn it on. It tunes the chosen VFO to the five frequencies in turn, a little
  over three minutes each, 16 minutes in all. Turned off, it takes the VFO back to its frequency, mode and filter. Tuning
  that VFO yourself or transmitting stops it at once, and the VFO stays where it is.
- Double-click a band in the list to tune to its beacons. Use CW mode to hear them.
- **Never transmit on these frequencies.** The computer's clock has to be right to about a second. Some beacons are off the
  air for months at a time; the project's page tells which.

## Find a clear frequency

**Find clear** (⇧⌘F) shows where there is room to call CQ, in the mode of the chosen VFO. The places are marked green on
the spectrum, the best one brightest, and listed with how long each has been quiet and how far it is to the nearest signal
beside it. **Tune to it** goes to the best; double-click another one in the list or on the spectrum. This does not transmit.

- The app keeps track of the whole span from the moment it connects, so pauses between overs do not look like a free
  frequency for long. Nothing is suggested before 10 seconds of listening, and longer is better: a station can listen for
  a minute.
- It also says whether your own frequency is in use.
- It leaves out the usual FT8, FT4 and WSPR frequencies, the beacons, 14.230 and 14.300 MHz, and places where a cluster
  spotted someone in the last 10 minutes.
- **It knows only what your antenna hears.** Listen, and ask whether the frequency is in use before you call.
- CW, digital and phone go by the US band plan, with the limits of the Extra class. **Stay within your own license.**
- It works in CW, SSB, AM and the data modes, but not on 60 m or in FM, which have channels.

## Messages

**Messages** (⇧⌘M) sends CW texts, and plays the voice messages recorded in the K4. **It transmits.**

- Nothing is sent until you tick **Allow transmitting**. That is off again at the next start, when the connection ends and
  when you close the panel. Stepping through beacons also clears it. The app blocks CW and voice messages while
  stepping or when the reported transmit frequency matches a beacon, including split and XIT. The radio's own controls
  can still transmit. After changing transmit settings, wait for the K4 to confirm them before sending.
  **TX TEST CONFIRMED** appears when the radio reports test mode is on.
- If the K4 rejects a change, **Messages** lists the outstanding CAT commands. Choose **Recheck K4** to turn off
  **Allow transmitting** and read the radio's current settings. Check the transmit frequency, mode and TX test
  status before enabling sending again. A pending change on the receive-only VFO matters if it becomes the transmit VFO.
- **Stop** ends any transmission at once, and **Esc** does so while a message is being sent. Closing the panel or the app or
  disconnecting stops a message too.
- Which buttons you see depends on the mode of the VFO that transmits: B in split, otherwise A. In CW there are eight texts,
  with what will be sent beside each. In SSB, AM and FM there are the K4's messages 1 to 8. Record those on the radio.
- **CW keyboard** defaults to line entry. Type in the field below the eight messages, edit the line, then press
  **Enter** to send. Check **Send as I type** to send each key immediately while the field has focus. A draft
  stays separate and returns when you switch back. Live typing ignores paste and held keys. Backspace cannot
  retract a character already sent. After 60 characters, wait for the K4 to finish before continuing.
  Stop, Esc during a send, closing the panel or clearing **Allow transmitting** resets live typing.
- **Edit** changes the names and texts. **{MYCALL}** is your callsign from **Spots…**, and **{CALL}** the station's. Type
  that one, or click the callsign that the skimmer read on VFO A. It is cleared when you tune to another station.
- A text can have 60 characters. The K4 has it whole, so if the network fails it still sends it to the end. Then only the
  radio itself can stop it sooner.
- **TX test, no power** is the K4's own test mode. Use it to try the messages first.

## Record and play back

**Record** saves everything the K4 sends, both receivers' whole spans, with the radio's frequency, mode, filter and
S-meter. Choose an I/Q recording in **Play…** to use the app as if it were live, with spectrum, audio, noise reduction,
blankers and skimmer. Tune, click and change mode or filter as usual, anywhere in the recorded span. **As recorded** goes
back to where the radio was at the time, and **Back to live** reconnects. New recordings also keep split, XIT,
TX test status and keyer speed when CAT reports them. **As recorded** shows the recorded split and XIT markers.
Older files without these fields still play.

- Files go to `Music/shK4-IQ`. At 192 kS/s and 24 bits, one receiver takes about 69 MB a minute and both take 138 MB.
  Recording stops by itself when less than 2 GB is left on the disk.
- I/Q and audio recordings close if the connection fails permanently. If the disk falls behind and a recording buffer
  fills, the app saves the queued data and warns you. Wait for **Stopping…** to clear before starting another recording.
- Stations heard in a recording are never sent to your logger.
- The K4 sends no I/Q while transmitting. Such pauses are shortened to a second.
- `shK4-IQ --play file.k4iq` starts with a recording. The file format is described in `src/net/IqRecording.h`.

### Recording browser and bookmarks

**Play…** lists I/Q and WAV recordings, newest files first. Search by filename, frequency or bookmark name.
Use **Bookmarked** to see only recordings with marks. **Change folder…** browses another folder without changing
where new recordings go. Double-click an I/Q file to play it here or a WAV file to open your system audio player.

1. During saved I/Q playback, click **Bookmark** or press **⌘B** on Mac or **Ctrl+B** on Windows and Linux.
   The time is captured when you press the button, so you can take your time entering a name.
2. Open **Play…** again and double-click a bookmark or select it and click **Play from here**. Playback starts
   at that time with the radio's recorded tuning. The frequency and mode shown beside the bookmark are for reference.
3. Use **Rename…** or **Remove** to edit bookmarks. Keep the adjacent `.k4iq.bookmarks.json` file with its
   recording when copying or moving it. The recording itself stays unchanged.

To bookmark an instant replay, save it first and open the saved recording.

### Interrupted recordings

Open **Play…** after an interruption. The browser checks the folder in the background and skips recordings the
app is still writing. A large unfinished I/Q file may take a while to scan.

- **Recovered** means the app rebuilt the I/Q timeline from the complete frames it could read. Play it directly,
  or choose **Save recovered copy…** to create an indexed file that opens faster. Bookmarks stay with the original.
- **Interrupted** marks a WAV with the app's stereo PCM header and a mismatch between the header and file length.
  **Recover and play** writes a corrected copy beside the original and opens it in the system player.
  **Save recovered copy…** lets you choose a different location.

Recovery keeps complete frames only and never replaces an existing file. The original stays unchanged.

### Instant replay

Missed a call? **Replay** (⇧⌘R) plays the last half minute again, without having pressed **Record**. Press it again to go
10 seconds further back, or drag the slider to any point. Both receivers' whole spans are kept, so you can tune elsewhere,
narrow the filter or let the skimmer read it. The radio stays connected and is not tuned by what you do in the replay.

- It returns to live by itself at the end, with **Back to live**, or as soon as the K4 transmits, so that you hear the
  answer to your call. What came in meanwhile is not skipped for good: press **Replay** again to hear it.
- **Save** keeps everything it can go back over as a recording.
- **Keep for Replay** under **Setup…** sets how far back it goes, normally 3 minutes, or turns it off. It is held in memory
  and never written to the disk unless you save it: about 90 MB a minute for both receivers at 192 kS/s and 16 bits, 140 MB
  at 24 bits, and at most 1 GB. While a replay is open, what comes in is kept as well, so it can take up to twice that.
  Connecting anew starts it over.

### Record what you hear

**Record audio** in the audio strip saves what you are listening to as a WAV file, also in `Music/shK4-IQ`, named after
the time, frequency and mode. It takes about 12 MB a minute. The volume and **Mute** do not change it, and with
**MAIN + SUB** each receiver has its own channel. It works in playback too, to make a sound file from an I/Q recording.

- **Record audio without noise reduction too** under **Setup…** writes a second file, also without equalizer and squelch,
  in step with the first, to compare
  the methods or to try other software on.
- Nothing is recorded while you transmit, as the K4 sends no I/Q then.

## Voice text

**Voice text** (⇧⌘T, or its button at the top once you choose it under **Display › Buttons at the Top**) writes down what is
said on the VFO you listen to, in LSB, USB, AM and FM. It is worked out on this computer: no sound leaves it.

- The first time it asks to download a speech model, Whisper, from huggingface.co, checked by SHA-256. The **Large model**
  (574 MB) reads best and is the usual one on a Mac, where the graphics chip does the work. On Windows and Linux the
  processor does it all, so the **Small model** (190 MB) is the usual one there: it is several times faster, but gets more
  words and calls wrong. A fast computer may manage the large one.
- Text appears a few seconds after a pause. Someone who does not pause is cut after at most 14 seconds.
- **Calls spelled in phonetics** are written as calls: "Whiskey Alpha 3, Uniform Kilo Charlie" becomes **WA3UKC**. **Cyan**
  ones are in Super Check Partial. **Amber** ones only look like a call, and may be misheard.
- The model writes something believable even when it cannot make out the words. What is most likely made up is left out, and
  what may be is in gray italics, or hidden without **Doubtful too**. Strong stations read well, weak ones poorly or not at
  all. Check anything you want to log.
- It is meant for English. The squelch, equalizer and noise reduction do not affect it, and it also works with the audio off.
- On an M4 the large model took about a fifth of the time that was spoken. On Windows and Linux it uses at most half of the
  processor, and gives way to other programs. On a computer that cannot keep up, some is left out and the panel says so.
  While open, the large model takes about a gigabyte of memory. Closing the panel stops the work.

## Skimmer

Click **Skimmer** to find and decode the CW, RTTY, PSK31, FT8 and FT4 in both receivers' spans. Callsigns appear above their
signals on the spectrum, and a list shows frequency, mode, speed, signal-to-noise ratio (in 500 Hz, for FT8 and FT4 in
2500 Hz) and the latest text.

- **Skimmer List** (⇧⌘L) in the Display menu hides the list, as does closing it, and brings it back. The skimmer goes on
  without it: names on the spectrum, spots for your logger and alerts all still work.
- **CW**, **RTTY**, **FT8, FT4** and **PSK31** choose what to decode, and **List only CQ** leaves the rest out of the list.
- **Usual places only** looks for CW in the CW part of each band, and for FT8, FT4 and PSK31 at their standard frequencies.
  Without it the whole span is searched, which also finds FT8 and PSK31 on unusual frequencies but takes more of the processor:
  for FT8 in 192 kHz, about half a core more on an M4.

- **Cyan** calls are in the [Super Check Partial](https://www.supercheckpartial.com) database, so the copy is very
  likely right, or came by FT8 or FT4, which check themselves. **Amber** calls only look like callsigns. Many real stations are not in the database.
- Double-click a name or a row to tune there. With **Sync K4** off, one click listens there in the right mode.
- **The text of the station you are tuned to** runs in a line under the spectrum, in CW, RTTY and PSK31, with its callsign and speed. With
  **MAIN + SUB** there is one for each. **Clear** erases the CW text on that line and decoding continues. That station is decoded even when the limit is reached.
- **DeepCW** is a neural decoder that copies down to about the noise level in a CW filter. In our simulation 40
  stations took about 2.5 cores of an M4. **ggmorse** took 0.3 but needs better signals.
- The limit sets how many CW signals are decoded at once, strongest first. Text appears 5 to 8 seconds after it was sent.
- **FT8 and FT4** are read at the end of each period, every 15 and 7.5 seconds. Many stations share a few kilohertz, so
  they show as one label such as "FT8  42" until you zoom in. Double-clicking one tunes to the dial frequency, such as
  14.074. This computer's clock must be right within a second.
- **RTTY** is found anywhere in the span, with the usual 45.45 baud and 170 Hz shift, either way up. The frequency shown
  is that of the mark, as on the K4.
- **PSK31** is found around its usual frequencies, such as 14.070 to 14.074, in the BPSK31 form nearly everybody uses. In
  our simulation calls were read down to 3 dB below the noise in a CW filter. The frequency shown is the middle of the
  signal, as on the K4 in **PSK D**; in **DATA A** set the dial about 1.5 kHz lower to hear it.

The DeepCW model (15 MB, checked by SHA-256) and the callsign database (renewed weekly) download on first use. DeepCW
needs ONNX Runtime when building: `brew install onnxruntime`.

### Working a pileup

**Pileup** helps with a CW station that works split. Put VFO A on the station and turn on the **Skimmer** with **CW**. From
what both sides send, the panel lists whom the station gave a report and where that caller was, and says whether it stays
on one frequency, moves up or down in steps, or listens here and there. The callers it worked are marked ✓ on the spectrum.

- **Call here** marks a suggestion: the next step, or where it last worked someone, moved a little if others are sending
  there. **Set VFO B there** tunes VFO B to it, in the mode of A, and turns on split. This does not transmit.
- It runs about 10 seconds behind, because the Morse has to be decoded first.
- `~` marks a place found from the caller's report alone. *not heard* means that the caller could not be copied here,
  which is common when it is far away or many send on top of each other.
- Use **DeepCW**. In a large pileup raise the limit of signals, as callers beyond it are not decoded.
- It looks up to 10 kHz either side of the station. Tuning VFO A away from it, or **Start over**, clears the list.

## Spots: DX clusters and your logger

**Spots…** (⇧⌘S, in the Display menu) brings several sources together and hands them to your logger as if they were one DX cluster:

- the skimmer, as spots from `YOURCALL-#`: only stations calling CQ, with any words before the callsign, such as
  `CQ TEST DE`, `CQ POTA DE` or just `CQ`
- any number of telnet DX clusters, including the [Reverse Beacon Network](https://www.reversebeacon.net)
- [Parks on the Air](https://pota.app) activators, with the park number

Enter your callsign, tick the clusters you want and press **Save and connect**. In QLog, connect the DX Cluster window
to `localhost:7300`. Only programs on the same computer can connect.

- **Repeats:** spots from people are passed on once, even when several clusters carry them. Machine spots are thinned to
  one per station and frequency every 10 minutes, because the Reverse Beacon Network reports each one many times.
- **Commands and spots you send from the logger** go to the first connected cluster in the list that takes them.
- **Only cyan calls** applies to the skimmer: of CW, RTTY and PSK31 it sends just the calls in Super Check Partial, which keeps
  out most wrong copies. To send no FT8, turn off *Digital* under **Filter**. Turn it off for park activators, who are often not listed.
- **Recent spots:** on connecting, the app sends `sh/dx/100` to each DX cluster to fetch the spots from before. You can
  change the command, or empty it. These are for the spectrum and the alerts, and are not sent to the logger.
- **Drop spots after** sets how long a spot stays without being repeated, 30 minutes to begin with. Spots from before go
  by the time the cluster gives for them.
- **Needed** tab: choose your log, and spots of a new country, or a new band or mode (CW, voice, digital) for that
  country, turn pink on the spectrum and say what is new. The skimmer's list gets a **New** column. The log can be QLog's
  own `qlog.db` or an exported `.adi` or `.adx` file. It is only read, never changed, and read again within half a
  minute of a change. If you choose one of QLog's dated backups, the app uses the newest one there. You can count only
  contacts confirmed by card or LoTW, show only needed spots, and be alerted to new countries or to everything marked.
- **Filter** tab: choose bands, modes and the continents spots are reported from, and leave out callsigns or spotters.
  `*` stands for any characters and `?` for one. `W1AW` also covers `W1AW/4`, `W1AW/KH6` and so on. *Only from spotters*
  with the prefixes of your area shows what can be heard near you.
- **Heard by** in the main window lists the Reverse Beacon stations and people that reported *your* callsign in the last
  hour, with signal strength, speed and country, and the best report from each continent. Call CQ and send your callsign
  twice; reports take a few seconds. It needs a Reverse Beacon source (CW, or FT8 for that) or PSK Reporter ticked here and
  ignores the filter. To compare antennas, press **Start over** after switching and call again.
- **Who hears me, from PSK Reporter** adds the stations that reported you to [PSK Reporter](https://pskreporter.info),
  mostly in FT8, FT4 and PSK31, to **Heard by** and the map, where they are at the locator they gave. The app asks every
  5 minutes, as the site wishes, so give it some minutes after calling. The site learns which callsign is asked about.
- **Publish what my skimmer hears on PSK Reporter** is off unless you tick it. It sends the stations your skimmer hears,
  with frequency, mode, time and strength, every 5 minutes. **Anyone can see them there with your callsign and the locator
  you entered on the map**. Without a locator nothing is sent. Reports older than ten minutes are discarded.
  Moving to a different locator clears queued reports and starts a new duplicate check for each station, band and mode.
  At a given location, each combination is reported at most once an hour. In CW, RTTY
  and PSK31 only those calling CQ whose call is in Super Check Partial are sent, and nothing from recordings.
- **Alerts** tab: callsigns, prefixes and parks to be told about, with a sound and a banner that offers to tune there.
  While the app is in the background macOS shows a notification with the same offer. That needs a signed app and your
  permission. On Windows, click the notification to bring the app up.
- **Show on the spectrum** also names cluster spots (violet), park activators (green), stations on your alert list (gold)
  and needed ones (pink) above their frequencies.
- Most clusters allow one connection per login. If another program uses the same cluster, give this one a login such as
  `YOURCALL-2`.

## Build

Qt 6 and C++20. macOS, Windows and Linux have release scripts.

    brew install qt cmake ninja qtkeychain fftw
    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/opt/homebrew
    cmake --build build
    open build/shK4-IQ.app

`qtkeychain` is optional and enables **Remember** for the password.

DFNR is unavailable in macOS virtual machines because DeepFilterNet requires hardware features they lack.
If it crashes the app elsewhere, start the app with `K4IQ_NO_DEEPFILTER=1` in the environment.

DeepFilterNet is optional and built separately, from source, in a minute or two:

    brew install rust
    tools/build_deepfilter.sh
    cmake -S . -B build && cmake --build build

### Make a Mac app to pass on

    brew install cmake ninja rust
    SIGN_IDENTITY='Developer ID Application: Name (TEAMID)' NOTARY_PROFILE='profile-name' ./scripts/release-macos.sh

This builds and tests a release, bundles every library with its license, signs the app, has Apple notarize it and leaves
a disk image in `dist/`. Add `--no-notarize` for a trial that sends nothing to Apple. The result needs an Apple silicon
Mac with macOS 13.3 or later. Homebrew's libraries only run on the newest macOS, so the script first runs
`tools/build_deps.sh`, which puts others into `deps/`: about 1 GB to download and unpack, once. The license is the GPL, so whoever gets the app must be able to get its source code too.

### Make a Windows app

GitHub does it: on the **Actions** page choose **Windows → Run workflow**, and take the zip file from the finished run.
It also builds for every pull request, and adds the zip file to each release you publish. The app is tested and then
started once against the simulator, and the run includes a picture of its window.

On a Windows PC, run `scripts/release-windows.sh` in Git Bash. The top of the script lists what it needs.

### Make a Linux app

GitHub does this too, under **Actions → Linux → Run workflow**, for pull requests and for each published release. The
result is an AppImage for 64-bit Intel and AMD processors, built on Ubuntu 22.04, so it needs a system from about 2022
or later. To run it:

    chmod +x shK4-IQ-*-linux-x86_64.AppImage
    ./shK4-IQ-*-linux-x86_64.AppImage

If it says that FUSE is missing, add `--appimage-extract-and-run`. **Remember** for the password needs a keyring such as
GNOME Keyring or KWallet. It has been tested only against the simulator so far, not with a K4.

On a Linux PC, run `scripts/release-linux.sh`. `.github/workflows/linux.yml` lists the packages it needs.

## Develop without the radio

    python3 tools/k4sim.py                       # then connect to 127.0.0.1, password "test"
    python3 tools/k4sim.py --pulses              # the same, with power-line noise for NB and WNB
    python3 tools/k4sim.py --rate 48000 --beacons   # the NCDXF beacons, by the clock
    cd build && ctest -j6 --output-on-failure

## Layout

| Path | Contents |
| --- | --- |
| `src/net/IqClient` | TLS + SCRAM login, framing, reconnects. Emits `IqFrame`. Runs on a worker thread |
| `src/net/CatClient` | CAT Auto-Info and tuning |
| `src/dsp` | Spectrum, demodulator, noise reducers and AGC. No Qt GUI or audio device code |
| `src/audio` | Sound output with clock-drift correction |
| `src/ui` | Window and panadapter/waterfall widget |

`IqFrame` (`src/net/IqProtocol.h`) is the hand-off point for new processing of the raw I/Q: connect another
consumer to `IqClient::frameReceived`. New audio noise reduction methods implement `NoiseReducer`.

## License

Copyright (C) 2026 Michael Morgan (AA5SH). Free software under the GNU General Public License, version 3 or later: see
[LICENSE](LICENSE). It comes with no warranty. Third-party components and credits are in
[ACKNOWLEDGMENTS.md](ACKNOWLEDGMENTS.md).
