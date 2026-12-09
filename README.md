# Conversations

By Life Pass Filter. In Reaper and other hosts it shows as **Conversations (Life Pass Filter)**. (Before v0.6.1 it was called LPF Dialogue: see "Install" to remove the old copy.)


A plugin that listens to what you play (any sound: guitar, voice, field recordings… or MIDI) and answers you in MIDI. Everything runs locally: no network, no remote AI.

- **Listening**: onsets (spectral flux), pitch (YIN), level, brightness, noisiness. Sounds without a clear pitch are heard too: their brightness becomes a pitch.
- **Memory**: remembers what you played (intervals, rhythms, durations, dynamics, notes used).
- **Answers, as phrases**: it takes a motif from what you just played (or a related idea it remembers) and develops it the way a musician does: repeats it, moves it along the scale, turns it upside down, stretches or tightens its rhythm, and ends the phrase on a stable note, held. Your articulation (legato or detached), your rubato and your dynamics shape the whole phrase. What you sing or play legato, it plays legato too, gliding from note to note with pitch bend.
- **Chords**: a second voice, a bass note held under the phrase, or full chords, struck, strummed or broken (arpeggio). When you play chords, it answers with chords: your progression, developed, in your rhythm, voiced so that each chord moves as little as possible from the last.
- **Reactivity**: from "reflex" (an answer ~20 ms after each note) to "listening" (it waits for the end of your phrase), with "it cuts in" in between.
- **Harmony**: detects the scale (11 modes) and the current chord, including strummed chords. The interface shows them, and invented notes use them. Or you choose the scale: free, fixed (root + type) or your own notes.
- **Rhythm**: finds the pulse of *your* playing (not the song's tempo), how you divide the beat and your swing. On it, it answers your bars with your rhythmic patterns, more or less varied, or plays along with you, a bar behind or in your gaps.
- **Human feel**: Randomness (invented notes, ornaments, rests, shifted rhythms) and Humanize (varying reaction delay, micro-timing, phrasing).
- **Two listening modes**: Instrument, or Bright for birds and voices, and a two-handle range for the pitches it listens for (the low cut also filters out rumble and wind).
- **Expression**: velocity that follows you note by note (or imitates the phrase it quotes, opposes you, or stays fixed), holds its note as long as you hold yours, and can follow your bends and vibrato with pitch bend.
- **MIDI input**: it also listens to a keyboard or a MIDI item, alone or together with audio. Exact pitches, zero-latency answers, held chords recognised exactly.

## The interface

- **Guided setup** (first run only, then Help › Run the guided setup again, or from "Listens to"): 3 s of silence to learn your room, then you play a dozen notes (15 s at most). It sets what you play (audio, MIDI or both; an instrument or high sounds like birds, whistles, a voice), the pitches it listens for, the threshold just above the room noise, and follows your pulse if it finds one; it shows the chords and scale it heard. Each finding has a button to correct it; Cancel puts everything back. It stays quiet meanwhile.
- **Listens to** (top): a small menu: Audio / MIDI / Both, Instrument or Bright, Measure silence, and the guided setup. **Answers on**: the output MIDI channel (1 to 16), a test note, the routing check.
- **The state, in plain words**: LISTENING, WAITING (with a countdown of the silence before it answers), ANSWERING, or "your turn". Memory, Freeze and Clear (with confirmation) sit next to it.
- **The conversation**: the last 12 seconds on two lanes, You and It, with the reason under each answer ("after 0.8 s of silence", "cut in after 5 notes", "reflex", "plays along at 100 BPM"). The thickness of each note is its velocity.
- **What it hears**: level meter with the threshold in orange, a Measure silence button, the detected note (or, for a chord heard by ear, how many notes it has), scale and chord.
- **Simple / Expert** (right panel, remembered). *Simple*: three questions, each a slider with a sentence saying what it will do: When does it answer? How close to you? How much does it say? *Expert*: every setting, in seven categories that open and close (remembered), each showing a summary when closed: **When it answers** (patience, cutting in, following your rhythm, length, the song's grid), **Imitation** (imitates or contradicts, its own notes, quoting, memory), **Feel and expression** (feel, dynamics: follows you, imitates, opposite or fixed, with its amount and the loudness range of your attacks; held notes, bends and vibrato, your synth's bend range, chords, arpeggio), **Ear** (Instrument/Bright, the pitches it listens for on two handles, sensitivity), **Scale** (Auto / Free / Fixed / Custom on a one-octave keyboard, and how strictly), **Its range**, **MIDI** (source, channels, MIDI thru). A setting that doesn't apply right now is greyed, and its category says why.
- **Mouse wheel**: it scrolls, it never moves a slider (drag, or click then use the arrow keys).
- **On the song's grid** (transport running): Free, 1/4, 1/8, 1/16 or **Auto**. Auto places each answer beat by beat on the subdivision that fits it best, simple ones first (quarters, eighths, sixteenths, triplets if you play triplets), and may start a phrase a little later to land it cleanly. It keeps your swing (learnt from your off-beat eighths), and with Feel it stays alive: a little behind on off-beats, a touch ahead on strong beats, leaning like you do, as a slow drift rather than a jitter (at 100 %: within ~0.02 beat of the grid).
- **Routing check** ("Nothing coming out?" at the bottom): three checks (incoming sound, answers sent in the last minute, your synth), a test note, and the steps for Reaper, Ableton Live and the standalone app.
- **Display and accessibility** (kept for all projects): Paper, Ink and Max contrast themes; 100, 125 or 150 % size (the window grows, nothing gets cut off; you can also drag the corner); screen-reader announcements (state, scale and chord); a steady orange frame while it answers; reduced motion; shapes as well as colours.
- **Keyboard**: one shortcut, ? for help (every other key is left to your host: Space for its transport, and so on). Without a mouse: Tab / Shift+Tab to move between controls (visible focus frame), ← → to adjust (Shift for fine), Del for the default value, Esc to close.
- Text in Atkinson Hyperlegible (a typeface designed for legibility), titles and values in Space Mono. Contrast ≥ 4.5:1 in all three themes; the bright orange is only used as a background.

Formats: VST3, AU (macOS), Standalone. The plugin passes audio through untouched and adds a MIDI output.

## Install

Download the archive for your system from the latest release: https://github.com/lifepassfilter/LPF_Conversations/releases/latest

**What's in the archive**

| File | What it's for |
|---|---|
| `Conversations.vst3` | The plugin, for Reaper and other music software. The only file you really need. |
| `Conversations.component` (Mac) | The same plugin in AU format, for Logic or GarageBand. |
| `Conversations.app` (Mac) / `Conversations.exe` (Windows) | The standalone app: the plugin without any music software. For Ableton Live (which doesn't receive MIDI from a plugin), or to play straight into a synth or the Ableton Move over USB. Optional. |
| `conversations_cli` / `conversations_cli.exe` | The command-line tool (see "Offline tool" below): a WAV or MIDI file in, its answers out as a MIDI file. Optional. |
| `README.md` | This manual. |

**Mac**

1. Unzip `LPF-Conversations-macOS.zip`.
2. Copy `Conversations.vst3` to `~/Library/Audio/Plug-Ins/VST3` and `Conversations.component` to `~/Library/Audio/Plug-Ins/Components`.
3. The files are not signed. In Terminal, once per file:
   `xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"Conversations.vst3"` (same for the `.component` and the app).
4. In Reaper: Options › Preferences › Plug-ins › VST › Re-scan.

**Windows**

1. Before unzipping: right-click `LPF-Conversations-Windows.zip` › Properties › tick **Unblock** › OK.
2. Unzip, then copy the whole `Conversations.vst3` folder to `C:\Program Files\Common Files\VST3` (Windows asks for administrator permission).
3. In Reaper: Options › Preferences › Plug-ins › VST: check that this folder is in the list, then **Re-scan**. The plugin is called "Conversations (Life Pass Filter)".
4. The standalone app is not signed: on first launch, "Windows protected your PC" › **More info › Run anyway**.
5. If a message mentions `VCRUNTIME140.dll`: install the "Microsoft Visual C++ Redistributable" (x64) from Microsoft's website.
6. For Ableton Live: run the standalone app, send its MIDI output to a **loopMIDI** virtual port (free), and pick that port as the MIDI input of the synth track in Live.

**Coming from LPF Dialogue (v0.6.0 or earlier)**: delete the old `LPF Dialogue.vst3` (and `LPF Dialogue.component` on Mac), then re-scan. Projects that used it open with Conversations and keep their settings: only the name changed.

## Settings (parameter names in the host)

| Setting | Effect |
|---|---|
| **Patience** ("When does it answer?") | Far left (under 3 %): **plays along** with you on your pulse (needs Groove; until it finds your pulse, it answers every note). Then: answers every note. 100 %: waits for ~2 s of silence. In between, it answers after a few notes or a short silence. |
| **Groove** ("Does it follow your rhythm?") | 0 %: free timing, no pulse. Above: once your playing has a clear pulse (shown under "Pulse"), its phrases start on your beat and take the rhythm of your last bars, slot by slot, with your swing; the higher, the tighter on your grid and the fewer rhythmic variations. Pitches over that rhythm: yours (Fidelity) or its own melody. Sounds without pitch (percussion, beatbox) get answers on one or two notes. Reflex answers (every note) stay immediate. |
| **Interruption** | 0 %: never plays at the same time as you and **stops as soon as you start again**. Up to 50 %: cuts in now and then (twice the value, in % of the chances), and still stops when you start again. From 50 %: answers every time its patience is reached, even if you're still playing. Above 0 %, a note left ringing at the end of a phrase counts as the end of the phrase (it doesn't wait for it to die away). |
| **Length** | Number of notes in the answer relative to what it just heard (×0.25 to ×2). |
| **Memory** | 0 %: only remembers the last 8 notes. 100 %: the last 4096. |
| **Fidelity** | 0 %: recombines freely. 100 %: quotes long fragments of your playing. On your pulse: how often it keeps your own notes over your rhythm (100 %) rather than taking off with a melody of its own (0 %). |
| **Contrast** | 0 %: imitates. 100 %: opposes (other register, rhythm opposite to your density, inverted contour). On your pulse: the chance that it plays in your gaps instead of on your rhythm. |
| **Scale** | **Auto**: the scale it hears from you (or the notes you played, until it is sure). **Free**: every note allowed. **Fixed**: a root and one of 11 scale types. **Custom**: the notes you click on the keyboard. |
| **Scale lock** ("It stays in the scale") | Probability of staying in that scale. |
| **Randomness** | Adds invented notes: chord tones at the start and end of phrases, scale notes elsewhere. Also adds grace notes, rests, shifted rhythms and a varying answer length. It sometimes lets a chance to answer go by, and says more the next time. |
| **Humanize** ("Feel") | Phrasing like yours: pushes a little toward the top of the phrase, broadens the end, breathes between ideas, lets the last note ring; a varying reaction delay. At 0: strict timing. |
| **Chords** | 0 %: a single line. Then a second voice (a third or a sixth below) on its long notes, a bass note held under the phrase (from 50 %), and full voicings (from 70 %). When you play chords (strummed or on a keyboard), it answers with chords on your progression. |
| **Arpeggio** | 0 %: its chords are struck together (strummed, low to high, if you strum). 100 %: broken, note after note, over the length of each chord, up then down. |
| **Listening mode** | **Instrument**: for guitar and instruments. **Bright**: onsets separated from 15 ms (trills), glides followed note by note. For birds and spoken or sung voice. Picking one also sets its usual band (55 Hz - 2 kHz, or 100 Hz - 10 kHz). |
| **Low cut / High cut** | The pitches it listens for. Below the low cut, sound is filtered out before listening (rumble, wind, handling noise). Above the high cut, notes are not heard as pitches. |
| **Velocity** | **Follows you**: each answer note takes the accent of your note at the same place in your last notes. **Imitates**: the accents of the phrase it quotes. **Opposite**: soft when you are loud. **Fixed**: always Fixed velocity. |
| **Velocity amount** | 0 %: every note at your current level. 100 %: like you. 200 %: exaggerated. |
| **Loudness range** (audio) | Auto (default): it learns the range of your attacks, whatever your mic gain. Off: your softest and loudest attacks in dB (two handles; an orange mark shows your last attack). |
| **Held notes** | The chance that, while you are still holding your note, its answer note is held too and released with yours (8 s at most). At 100 % in reflex mode, every note you hold, it holds. |
| **Bends** / **Bend range** | Follows your bends, slides and vibrato (audio) or your pitch wheel (MIDI) with pitch bend on its sounding notes. Set Bend range to your synth's pitch bend range (±2 by default on most synths). Its own glides use it too: with ±2 only small glides glide, larger ones become separate notes; ±12 suits voices and birds (set your synth to match). |
| **Lowest note / Highest note** | Range of the answers (folded by octaves). |
| **Sensitivity / Threshold** | Onset detection. Put the threshold just above the room noise (the meter shows the input level and the threshold). |
| **Grid** | Free, or answers locked to 1/4, 1/8, 1/16 while the host transport is playing. |
| **Source** | Audio, MIDI, or Audio + MIDI (for example guitar and keyboard together). |
| **Input channel** | MIDI channel it listens to (All or 1-16). |
| **MIDI thru** | Also sends the incoming MIDI to the output, mixed with the answers (then put the answers on another channel). |
| **Output channel**, **Freeze memory**, **Answer**, **Clear memory** | — |

Some starting points:
- **Ping-pong**: Patience 40 %, Interruption 0 %, Length ×1.
- **Echo / counterpoint**: Patience 0 %, Interruption 100 %, Length ×1, Contrast 30 %.
- **It cuts in**: Patience 50 %, Interruption 70 %.
- **Quotes only**: Fidelity 100 %, Contrast 0 %, Scale lock 100 %, Randomness 0 %.
- **Improv partner**: Patience 50 %, Interruption 30 %, Randomness 35 %, Humanize 50 %, Scale lock 80 %.
- **Groove** (character 7): plays along on your pulse, a bar behind. With Contrast up, it plays in your gaps.
- **Trading** (character 8): you play a bar or two, it answers them on your pulse with your rhythm.
- **Birds**: Bright listening, Highest note at maximum (answers are folded by octaves into the range), Scale lock 0 %, Threshold just above the wind.

## Routing in Reaper

1. Track 1 (your instrument or mic, monitoring on): insert **Conversations**.
2. Track 2: your synth (or LPF Granu, a sampler…).
3. Send from track 1 to track 2: Route button → *Add new send* → audio **None**, MIDI **All → All**.
4. Play.

**With MIDI**: set Source to MIDI. Track 1 receives your keyboard (armed, monitoring on) or holds a MIDI item. The send to track 2 stays the same. With MIDI thru, a single synth track can play both your keyboard and the answers; put the answers on another output channel if you want to keep them apart.

In MIDI, notes played together (within 30 ms) count as one melodic event, the top note. All notes are used to recognise the chord.

By ear (Instrument mode), a chord is heard note by note: about 0.1 s after the attack it finds the notes that were struck (up to 6, from 50 Hz to C6), leaving out what was still ringing from before. They appear together in the You lane, count as one event like keys struck together, set the chord, and you are answered with chords. A melody whose notes ring into each other stays a melody. Bright mode (birds, voices) listens for one note at a time. If its answers come back to it (MIDI loop), it recognises and ignores them: a note on its output channel and pitch arriving less than 100 ms after it played that note, or a note at the pitch and velocity it just sent, on any channel, within 300 ms (a loop gives back exactly the velocity it sent). By ear, an attack at the pitch (or an octave) of a note it started less than 80 ms before is its own synth reaching its input. In both cases "Routing check" shows "It hears itself", and the button at the bottom says so. Keep your keyboard and its answers on separate channels (it answers on channel 2 by default), especially when it plays along with you in unison. The pitch wheel of your keyboard is heard too (assumed ±2 semitones), for Bends.

In **Ableton Live**, a VST can't send MIDI to another track. Run the **Standalone** app instead, with its MIDI output going to a virtual bus (IAC on Mac, loopMIDI on Windows), which Live receives like a keyboard. A Max for Live device is an idea for later.

## Standalone → Ableton Move or another machine

The standalone app listens to your audio interface input and/or a MIDI input. In *Options → Audio/MIDI Settings*, pick the **MIDI input** (your keyboard) and the **MIDI output**: the Move over USB, an IAC bus, etc. By default JUCE mutes the audio input in standalone mode to avoid feedback (yellow banner): turn it back on if you're using headphones.

Watch out for musical feedback: if the answering synth can be heard in the mic, the plugin will end up answering itself. Use headphones, or raise the threshold.

## Offline tool

`conversations_cli` runs a WAV **or MIDI** file (.mid, format 0/1, tempo changes supported) through the engine and writes the answers to a MIDI file. It can also render a stereo preview: your playing on the left, the answers played by a small synth on the right.

```
conversations_cli phrase.wav answers.mid --render preview.wav --patience 0.6 --interruption 0 --contrast 0.3
```

Options: `--patience --interruption --length --memory --fidelity --contrast --scale --low --high --sensitivity --gate --seed --bright 1 --random --humanize --lowcut --highcut --velmode --velamount --scalemode --scaleroot --scaletype --groove --sustain --bend --bendrange --chords --arpeggio --phrases 0/1`. Pitch bend is written to the MIDI file. The tool also prints the detected scale and the last chord.

## Build

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

JUCE 8 is downloaded automatically (or use `-DLPFD_JUCE_DIR=/path/to/JUCE`). On Mac the build is universal (Apple Silicon and Intel). The plugins end up in `build/LPFConversations_artefacts/Release/`.

The GitHub Actions workflow (`.github/workflows/build.yml`) builds for macOS, Windows and Linux and runs the tests; releases contain the macOS and Windows builds only (the Linux build is used for testing). On every push to main, each platform publishes its zip to the release `v<version>` as soon as it is built (Windows does not wait for macOS), with the version number read from `CMakeLists.txt` (`project(LPFConversations VERSION …)`): to ship a new version, bump that number. The binaries are not signed (see "Install").

Extra fuzzing: `LPFD_FUZZ_SEEDS=40 ./build/lpfd_tests` runs the fuzz test with 40 random seeds.

Fonts: Atkinson Hyperlegible and Space Mono (SIL Open Font License, `assets/fonts/OFL-*.txt`), embedded in the plugin.


## Layout

- `core/`: dependency-free engine (listening, memory, generation, scheduling). Real-time safe: no allocation, no locks in `process()`.
- `plugin/`: JUCE wrapper and interface (`Ui.*`: themes, fonts, display settings, characters; `PluginEditor.*`: the screens).
- `tools/`: command-line tool.
- `tests/`: tests on synthetic signals: pitch accuracy, latency, reactivity modes, politeness, range, scale lock, grid, Bright mode (whistles, trills, glides, syllables), chords and scales, randomness and humanize, MIDI input, note-on/note-off balance, no allocation, fuzzing.

## Measurements (tests, 44.1 kHz)

- Pitch accurate to ±0.06 semitone from 82 Hz to 1.3 kHz. Onsets timed to within 0.3 ms.
- Note confirmed 20 ms after the attack (32 to 38 ms for low guitar notes, below 110 Hz).
- Reflex mode: answer at most 21 ms after the note it heard (35 ± 13 ms with Humanize at 100 %). On a plucked phrase (notes ringing into each other), every note answered within 33 ms with "Does it cut in?" at 50 % or 80 %.
- Same note re-plucked while it still rings, at the same loudness: 8 attacks heard out of 8.
- Notes ringing into each other (a guitar played openly, three notes sounding at once): 12 notes out of 12 heard at the right pitch (it removes the notes still ringing before looking for the new one; v0.7 heard octaves below and phantom low notes). A sung line with glides and vibrato: one note per sung note, 7 out of 7.
- Phrases: when you play legato, 71 % of its notes are joined to the next; detached, none. A sung line is answered with one gliding note (58 pitch bend steps), back to centre at the end. Chords you play are answered with up to 5 notes together; with Arpeggio 100 %, one after the other.
- Its own notes coming back on another channel 150 ms later: 6 out of 6 recognised, none in You. Its synth reaching the mic: 6 out of 6 recognised, none learnt.
- A phrase ending on a note held 4 s: answered 1.2 s after its attack instead of after the note dies away.
- Velocity, soft and loud notes in turn: every answer follows your accent (9/9 audio, 7/7 MIDI), from velocity 20 to 127 (audio) and 31 to 110 (MIDI); Opposite inverts all of them; Fixed gives 100 every time.
- Rhythm: a one-bar pattern at 100 BPM in 8ths → pulse 100 BPM, 2 per beat. Its answer repeats your pattern with every note within 12 ms of your grid; playing along, a bar behind, all notes on the grid and none after you stop; with Contrast, none at the same time as yours. Drum hits (noise bursts) → answers on 2 notes, on the grid.
- Scale: playing in C major, Fixed Eb major / Custom C-E-G keep every note in those; Free with randomness uses all 12 notes. MIDI legato and chords: every note closes on the timeline.
- Expression: A held note of 1.5 s gets an answer held 1.51 s. A bend of +0.6 semitone is followed to +0.56; a MIDI pitch wheel to +1 semitone to +0.99.
- Bright: whistles from 2.5 to 9 kHz accurate to ±0.2 semitone, note confirmed in ~7 ms. A 14-note trill of 30 ms notes fully heard (Instrument mode hears only 9). A 2 → 4 kHz glide followed as 7 rising notes.
- MIDI: reflex answer in the same block as the incoming note (0 ms). Held C-E-G-Bb recognised as C7. MIDI loop without self-dialogue. Channel filter, audio + MIDI mix, waits for keys to be released in listening mode. MIDI thru checked in a VST3 host.
- On the song's grid (120 BPM, MIDI phrases): 1/8 grid, every answer exactly on an eighth; Auto with straight eighths: all answers on eighths; Auto with triplets: it hears them (0.95) and answers on triplets; your swing (0.12 beat) comes back in its off-beats (0.10); Feel at 100 %: within 0.02 beat, later on off-beats than on beats.
- Chords by ear (14 voicings, 3 to 6 notes, piano and strummed strings, apart or ringing into each other): all heard as chords, 96 to 100 % of their notes found, 92 to 98 % of the notes found right. Single notes and melodies ringing into each other: 1 chord heard in 56 notes. Four piano chords → 19 notes in the You lane, answered with up to 4 notes together.
- Held chords (4 chords of 4 s, piano or a detuned synth pad): one attack each (v0.8.0 heard up to 8 per chord as their notes beat, and answered every one).
- Strummed chords recognised: C, Am, G7, Fmaj7, plus a C → G change. Am7 arpeggio recognised. Scales recognised: D dorian, A harmonic minor, minor pentatonic.
- Passes pluginval (strictness 10, editor included). MIDI output checked in a VST3 host.

## Current limits / ideas

- **Chords by ear**: a note doubled an octave above another is not counted separately (its partials are the lower note's), which does not change the chord. Very detuned or chorused pads can add a stray note. The notes of a chord are known ~0.1 s after its attack: in reflex mode the first answer starts before.
- Tuning reference A = 440 Hz; a badly detuned instrument confuses harmony detection.
- The memory is not saved with the project (only the settings are).
- Bends are measured from where your note started: a slide wide enough to be heard as a new note starts a new answer instead of bending the old one.
- The pulse needs a few bars of clear rhythm (about 6 attacks). Bars are assumed to be 4 beats (2 when the beat is slower than 75 BPM) for playing along; odd meters are followed beat by beat, not by bar.
- Ideas: vibrato learnt from yours on its long notes, a MIDI corpus loaded in advance ("learn" a style), timbre → CC (brightness, noisiness) to modulate the synth, a Max for Live device, a Schwung module for the Move.

## License

© 2026 Antoine Boucherikha (Life Pass Filter). Conversations is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public License, version 3 (see `LICENSE`). It comes with no warranty.

It is built with JUCE (used under AGPLv3) and other open-source components listed in `THIRD_PARTY_NOTICES.md`. Every release zip includes these files.
