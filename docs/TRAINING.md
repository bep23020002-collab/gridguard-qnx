# Training the AI advisor on real GridGuard readings

`ggai --profile` judges every ~10 s reading (current, voltage, power
factor, time of day) against a profile of **normal** behaviour learned from
real recordings of a GridGuard board. Training runs on the development PC
(Windows, Linux or macOS) with plain Python. There are no packages to
install.

The profile that ships in the repository (`tools/ggai_profile.h`) is trained
on **real data**: 209,738 readings from my own GridGuard board on one 13 A
socket, July to October 2026 (see `docs/model_card.md`). The synthetic
generator `tests/make_synthetic_csv.py` exists only to test the pipeline
without real data. To train on your own recordings, follow the steps
below.

## Windows (PowerShell)

1. **Python 3.8+** (once):
   ```powershell
   winget install -e --id Python.Python.3.12
   python --version
   ```
2. **Export the readings** from the GridGuard dashboard: History → Export
   → *All* (or *Month*). Put the CSV file(s) in the repository's `data`
   folder. That folder is git-ignored, so the full history never leaves
   your PC:
   ```powershell
   cd C:\path\to\gridguard-qnx
   mkdir data -Force
   Move-Item $HOME\Downloads\gridguard-*.csv data\
   ```
3. **Train.** Set `--rated` to the rating, in amps, of the circuit the board
   measures (13 for a Malaysian 13 A socket). `--label` describes the data
   and ends up in the model card:
   ```powershell
   python tools\train_ggai.py data --rated 13 --label "GridGuard board on one 13 A socket, home, 2026-11 to 2026-12"
   ```
   It prints the number of readings and days used, the warnings per day on
   training and held-out data, and how fast the **synthetic** test faults
   are flagged. It writes:
   - `tools\ggai_profile.h`: the model (hourly percentiles and spreads only)
   - `docs\model_card.md`: what the model was trained on and how it was tested
   - `tests\profile_vectors.csv`: C/Python parity vectors (dates shifted)
   - `data_sample\gridguard_sample.csv`: **one** day, with the date shifted to
     2026-01-01 and the device id removed
4. **Look before you publish:** open `data_sample\gridguard_sample.csv` and
   `docs\model_card.md`. Only these four files should be committed:
   ```powershell
   git add tools/ggai_profile.h docs/model_card.md tests/profile_vectors.csv data_sample/gridguard_sample.csv
   git commit -m "ggai: train profile on real GridGuard readings"
   git push
   ```
   Never `git add data`.
5. **Rebuild and deploy** as usual (`make`, then copy `build\x86_64\ggai` to
   the VM). On the Mac or any machine with a C compiler, `make test` checks
   that the C model on QNX gives the same scores as the Python training.

## Replaying a real day into QNX (no hardware needed)

On the QNX VM (as root):
```sh
slay -f gridguardd; gridguardd -s udp -r 13 -t 26 -U 520:520 &
ggai -U 521:521 --profile &
```
On the PC:
```powershell
python tools\replay_csv.py <qnx-ip> data --speed 60 --start 18:00
```
The screen shows `[REAL]` while it plays recorded readings. Type `o`, `m`
or `s` (then Enter) to add a **synthetic** overload, motor stall or short
circuit. The label then changes to `[REAL + SYNTHETIC ...]`.

## What the model is, and what it is not

- It is a per-hour envelope (99.5th percentile and robust spread) of the
  5-minute mean current, plus robust baselines for the voltage and the
  power factor. The score is the largest distance outside them, in robust
  standard deviations.
- It learns **normal** only. The recordings contain no known faults, so
  every fault used to test it is synthetic and labelled. Readings flagged
  by the system are never treated as ground truth.
- It works at the recordings' 10-second resolution, so it is for slow,
  subtle problems. Fast faults (short circuits) are handled by
  `gridguardd`'s fixed curves at 1 kHz, whether or not the AI is running.
- It does not reuse the ESP32 firmware's decision tree. That tree
  (`dt-20261020`) is effectively a single RMS-current threshold of about
  2.5 A.
