# Paxon-Modem

[Deutsch](README.de.md)

Firmware that turns the **Quansheng UV-K5** handheld into a packet radio transceiver with a built-in TNC.
[Paxon NT](https://github.com/udvlp/Paxon-NT) controls it like a PR430: one cable to the PC, no sound card,
no PTT line. With the device type 6PACK the data also flow without the remote control.

The detailed documentation linked below is in German; the texts on the radio's display are in English.

## Which variant

The two radios have different processors; each firmware runs only on its own. The **UV-K1** has the
processor and radio chip of the UV-K5 V3 and, according to a user's report, runs its firmware.

| | [UV-K5 V3, UV-K1](UV-K5-V3/README.md) | [UV-K5 V1](UV-K5-V1/README.md) |
|---|---|---|
| Current version | 1.9 | 1.8 (pre-release) |
| Processor, radio chip | PY32F071, BK4829 | DP32G030, BK4819 |
| Connection to the PC | USB-C; from 1.9 also the serial programming cable on the Kenwood jack (basically works on the radio; when transmitting, [beware of RF getting into the cable](UV-K5-V3/docs/BEDIENUNG.md#ferrit-und-antenne), in German) | serial programming cable on the Kenwood jack |
| AFSK 1200 | receive and transmit | transmit; receive with limitations (see below) |
| FSK 9600 (G3RUH) | receive and transmit | only with a sound modem on the PC |
| FM voice | yes | yes |
| Audio without filters for a sound modem on the PC | yes | yes |
| Status | tested on the radio (up to 1.4): AFSK 1200 on 2 m and 70 cm, FSK 9600 on 70 cm, squelch in FM; everything else only in the emulator | one user runs it on a real radio (receives AFSK 1200); everything else only in the emulator |

**Caution with the V1:** it is not well suited to decoding AFSK directly; better use the Paxon sound modem.
The received audio does not reach the processor there. In the V3 it arrives as an analog signal: the
processor samples it at 38.4 kHz and the firmware demodulates it itself, so filters, timing and decision
threshold can be matched to the signal. In the V1 the FSK receiver built into the radio chip decides every
bit, and the firmware only gets finished zeros and ones. Wrong ones can only be corrected afterwards, for
example with FX.25 if the other station transmits it.

## Getting started

1. Download the firmware from the [releases](https://github.com/udvlp/Paxon-Modem/releases).
2. **Back up the radio's calibration first**; there is only one of it. Then flash:
   [V3](UV-K5-V3/docs/BAUEN.md#flashen), [V1](UV-K5-V1/docs/BAUEN.md#flashen).
3. In Paxon NT add a port with the device type **PR430** on the COM port:
   [V3](UV-K5-V3/docs/BEDIENUNG.md#in-paxon-nt), [V1](UV-K5-V1/docs/BEDIENUNG.md#in-paxon-nt).
4. Make the first transmissions into a dummy load, at the lowest power.

**Poor reception with the V3?** The USB cable can carry strong interference into the radio. Ferrites on the cable and a
remote antenna help ([measurements and remedies, in German](UV-K5-V3/docs/BEDIENUNG.md#schlechter-empfang-durch-das-usb-kabel)).

The transmitter only works in 144–146 and 430–440 MHz.

Backing up and restoring the calibration while this firmware runs (V3 from 1.1, V1 from 1.2):
[V3](UV-K5-V3/docs/BAUEN.md#kalibrierung-sichern-und-zurückspielen),
[V1](UV-K5-V1/docs/BAUEN.md#kalibrierung-sichern-und-zurückspielen).

## Back to the original firmware

This works like flashing, and the calibration stays in place:
[V3](UV-K5-V3/docs/BAUEN.md#zurück-zur-originalfirmware), [V1](UV-K5-V1/docs/BAUEN.md#zurück-zur-originalfirmware).

## Building it yourself

The scripts are for PowerShell; [TOOLCHAIN.md](UV-K5-V3/docs/TOOLCHAIN.md) lists what has to be installed.
In the folder `UV-K5-V3` or `UV-K5-V1`:

```powershell
./build.ps1
./test.ps1
```

The tests run the finished image in an emulator against Paxon's own device drivers. For that, Paxon NT has
to be next to this repository as `Paxon-NT`; building does not need it.

The V1 shares HDLC, protocol and font from `UV-K5-V3/src`: changes there apply to both radios. The protocol
on the port is described in [PROTOKOLL.md](UV-K5-V3/docs/PROTOKOLL.md).

## License

Apache 2.0 ([V3](UV-K5-V3/LICENSE), [V1](UV-K5-V1/LICENSE)). The origin of the parts taken from other
projects is in `NOTICE` ([V3](UV-K5-V3/NOTICE), [V1](UV-K5-V1/NOTICE)).

Use at your own risk. Transmit only with an amateur radio license.
