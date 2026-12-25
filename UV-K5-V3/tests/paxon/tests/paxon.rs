//! Paxon's PR430 and 6PACK drivers talk to the firmware.

use devices::DeviceStatus;
use devices::pr430::{Mode, Pr430, Radio};
use devices::sixpack::Sixpack;
use devices::tnc::{Protocol, TncParams};
use uvk5v3_paxon_test::{MODE_AFSK, MODE_FM, MODE_FSK, Setup, frame};

fn params() -> TncParams {
    TncParams { port: "COM9".into(), baudrate: 57600, tx_delay: 25, persistence: 255, slot_time: 1, ..Default::default() }
}

fn pr430(want: Radio, frequency: u32, mode: i32) -> Setup<Pr430> {
    Setup::new(Pr430::new(&params(), want).with_seed(1), frequency, mode)
}

#[test]
fn pr430_reads_frequency_and_mode() {
    let mut s = pr430(Radio::default(), 438_300_000, MODE_AFSK);
    s.run(3000);
    assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
    let (status, text) = s.status.last().unwrap();
    assert_eq!(*status, DeviceStatus::Ready, "{text:?}");
    assert!(format!("{text:?}").contains("438.300 MHz, AFSK 1200"), "{text:?}");
    // -80 dBm
    assert_eq!(s.paxon.receiver().s_meter, 37 << 2);
    assert_eq!(s.paxon.receiver().centre, 0);
    assert!(s.debug.is_empty(), "{:?}", s.debug);
}

#[test]
fn pr430_sets_frequency_shift_mode_and_power() {
    let want = Radio { frequency: 438_500_000, shift: -7_600_000, mode: Some(Mode::Fsk), power: 2 };
    let mut s = pr430(want, 433_775_000, MODE_AFSK);
    s.run(3000);
    assert_eq!(s.radio(), (438_500_000, -7_600_000, MODE_FSK, 0x40));
    assert_eq!(s.paxon.radio(), (438_500_000, -7_600_000, Some(Mode::Fsk)));
    // once set, nothing is set again
    s.run(5000);
    assert_eq!(s.paxon.radio(), (438_500_000, -7_600_000, Some(Mode::Fsk)));
}

/// On 2 m the PR430 answer cannot name the frequency: Paxon asks for it in Hz.
#[test]
fn pr430_on_two_metres() {
    let mut s = pr430(Radio::default(), 144_800_000, MODE_AFSK);
    s.run(3000);
    assert_eq!(s.paxon.radio(), (0, 0, Some(Mode::Afsk)));
    s.run(3000);
    assert_eq!(s.paxon.radio(), (144_800_000, 0, Some(Mode::Afsk)));
    let (_, text) = s.status.last().unwrap();
    assert!(format!("{text:?}").contains("144.800 MHz, AFSK 1200"), "{text:?}");
    let f = frame(b"2 m");
    s.send(std::slice::from_ref(&f));
    s.run(2000);
    assert_eq!(s.received, [f]);
}

/// Between the 12.5 kHz steps the PR430 answer would name another frequency.
#[test]
fn pr430_between_the_steps() {
    let mut s = pr430(Radio::default(), 438_305_000, MODE_AFSK);
    s.run(3000);
    assert_eq!(s.paxon.radio().0, 0);
    s.run(3000);
    assert_eq!(s.paxon.radio(), (438_305_000, 0, Some(Mode::Afsk)));
}

#[test]
fn pr430_sets_two_metres() {
    let want = Radio { frequency: 145_637_500, shift: -600_000, mode: Some(Mode::Afsk), power: 1 };
    for from in [438_300_000, 144_800_000] {
        let mut s = pr430(want, from, MODE_FSK);
        s.run(3000);
        assert_eq!(s.radio(), (145_637_500, -600_000, MODE_AFSK, 0x10));
        s.run(5000);
        assert_eq!(s.radio(), (145_637_500, -600_000, MODE_AFSK, 0x10));
        assert_eq!(s.paxon.radio(), (145_637_500, -600_000, Some(Mode::Afsk)));
    }
    // and from there to 70 cm
    let want = Radio { frequency: 438_300_000, shift: -7_600_000, ..Radio::default() };
    let mut s = pr430(want, 144_800_000, MODE_AFSK);
    s.run(3000);
    assert_eq!(s.paxon.radio(), (438_300_000, -7_600_000, Some(Mode::Afsk)));
}

fn frames_go_round(mode: i32) {
    let mut s = pr430(Radio::default(), 438_300_000, mode);
    s.run(2500);
    let frames: Vec<_> = (0..7u8).map(|i| frame(&vec![i.wrapping_mul(37); 250 + i as usize])).collect();
    s.send(&frames);
    let mut ms = 0;
    while s.received.len() < 7 && ms < 20_000 {
        s.run(100);
        ms += 100;
    }
    assert_eq!(s.received, frames);
    s.run(500);
    assert_eq!(s.paxon.pending(), (0, 0));
    assert!(s.debug.is_empty(), "{:?}", s.debug);
    println!("mode {mode:#x}: 7 frames in {ms} ms");
}

#[test]
fn pr430_afsk_frames() {
    frames_go_round(MODE_AFSK);
}

#[test]
fn pr430_fsk_frames() {
    frames_go_round(MODE_FSK);
}

/// More than the queue of the radio holds: the port stops the host, less than the 10 s after
/// which Paxon takes the port for broken; nothing is lost and nothing remains pending.
#[test]
fn pr430_long_queue() {
    let mut s = pr430(Radio::default(), 438_300_000, MODE_AFSK);
    s.run(2500);
    let frames: Vec<_> = (0..18u8).map(|i| frame(&vec![i; 256])).collect();
    s.send(&frames);
    s.run(60_000);
    assert_eq!(s.received.len(), 18);
    assert_eq!(s.received, frames);
    println!("longest stall {} ms, write {} ms", s.longest_stall, s.longest_write);
    assert!(s.longest_stall > 0);
    assert!(s.longest_write < 9_000, "{} ms", s.longest_write);
}

/// The transmitter is locked: frames are reported at once, with the error, not after 20 s.
#[test]
fn pr430_transmitter_locked() {
    let mut s = pr430(Radio::default(), 438_300_000, MODE_AFSK);
    s.run(2500);
    s.allow_tx(false);
    s.send(&[frame(b"x"), frame(b"y")]);
    s.run(200);
    assert_eq!(s.paxon.pending(), (0, 0));
    assert_eq!(s.debug.iter().filter(|d| d.contains("TX-Unterlauf")).count(), 2, "{:?}", s.debug);
}

#[test]
fn pr430_calibration() {
    let mut s = pr430(Radio::default(), 438_300_000, MODE_AFSK);
    s.run(2500);
    s.calibrate(1);
    s.run(200);
    assert_eq!(s.paxon.calibrating(), (3, true));
    s.calibrate(0);
    s.run(14_000);
    assert_eq!(s.paxon.calibrating(), (0, true));
    s.run(1500);
    assert_eq!(s.paxon.calibrating(), (0, false));
}

/// Both drivers start it at whatever point of their second the user asks for it.
#[test]
fn calibration_at_any_time() {
    /// Its end is the only E0 of the radio.
    fn runs<P: Protocol>(mut s: Setup<P>, after: u64) -> bool {
        s.run(2500 + after);
        s.calibrate(1);
        s.run(200);
        s.calibrate(0);
        s.run(16_500);
        s.from_radio.iter().filter(|b| **b == 0xE0).count() == 1
    }
    for after in (0..1000).step_by(49) {
        assert!(runs(pr430(Radio::default(), 438_300_000, MODE_AFSK), after), "PR430, {after} ms");
        let sixpack = Sixpack::new(&params()).with_seed(1);
        assert!(runs(Setup::new(sixpack, 144_800_000, MODE_AFSK), after), "6PACK, {after} ms");
    }
}

/// A frame too long for the air is reported as not sent. A command of that length is no frame the host
/// waits for: nothing is reported.
#[test]
fn too_long() {
    // one setup at a time: it holds the lock of the simulation
    let answer = |bytes: &[u8]| pr430(Radio::default(), 438_300_000, MODE_AFSK).script(&[(10, bytes)], 100);
    let out = answer(&devices::sixpack::encode(0, 25, &[0x55; 450]));
    assert!(out.windows(2).any(|w| w == [0x48, 0xA0]), "{out:02x?}");
    let out = answer(&devices::pr430::command(&[0x33; 450]));
    assert!(!out.iter().any(|b| *b == 0x48 || b & 0xE0 == 0xA0), "{out:02x?}");
}

/// The bytes at their times, ms; whether a calibration has started (it ends with E0).
fn calibrates(bytes: &[(u32, &[u8])]) -> bool {
    let mut s = pr430(Radio::default(), 438_300_000, MODE_AFSK);
    s.script(bytes, 18_000).contains(&0xE0)
}

/// CALIBRATE counts only in the rhythm of Paxon's drivers, not as a damaged byte.
#[test]
fn no_calibration_by_a_damaged_byte() {
    // as the drivers send it
    assert!(calibrates(&[(0, &[0xE8]), (100, &[0xE0, 0xE8])]));
    assert!(calibrates(&[(0, &[0xE8]), (100, &[0xE0, 0xE8, 0x60])]));
    assert!(calibrates(&[(0, &[0x60, 0xE8]), (300, &[0xE0]), (1000, &[0x60, 0xE8])]));
    assert!(calibrates(&[(0, &[0x60, 0xE8, 0xE0]), (1000, &[0x70, 0xE8])]));
    // PR430: out of the RESYNC, also in the second with the LED byte and a question
    assert!(!calibrates(&[(0, &[0xE8]), (100, &[0xE0]), (200, &[0xE8])]));
    assert!(!calibrates(&[(0, &[0xE8]), (100, &[0xE0, 0x60]), (200, &[0xE8])]));
    assert!(!calibrates(&[(0, &[0xE8]), (100, &[0xE0, 0x60, 0x40, 0x3E]), (200, &[0xE8])]));
    // out of the LED byte
    assert!(!calibrates(&[(0, &[0xE8, 0xE0]), (100, &[0xE8])]));
    // 6PACK: out of the RESYNC, out of the LED byte
    assert!(!calibrates(&[(0, &[0x60, 0xE8]), (1000, &[0x60, 0xE0]), (2000, &[0x60, 0xE8])]));
    assert!(!calibrates(&[(0, &[0x60, 0xE8]), (1000, &[0xE0, 0xE8]), (2000, &[0x60, 0xE8])]));
    // from nowhere, in a frame, without a host
    assert!(!calibrates(&[(0, &[0xE8]), (50, &[0xE0]), (100, &[0xE8]), (200, &[0xE8])]));
    assert!(!calibrates(&[(0, &[0xE8, 0x40, 0x01, 0xE0, 0x02, 0x40]), (100, &[0xE8])]));
    assert!(!calibrates(&[(0, &[0xE0, 0xE8])]));
}

#[test]
fn pr430_fm() {
    let want = Radio { mode: Some(Mode::Fm), ..Default::default() };
    let mut s = pr430(want, 438_300_000, MODE_AFSK);
    s.run(2500);
    assert_eq!(s.radio().2, MODE_FM);
    assert_eq!(s.paxon.radio().2, Some(Mode::Fm));
}

/// The normal 6PACK driver of Paxon with the same firmware.
#[test]
fn sixpack_frames() {
    let mut p = params();
    p.baudrate = 9600;
    let mut s = Setup::new(Sixpack::new(&p).with_seed(1), 144_800_000, MODE_AFSK);
    s.run(1500);
    assert!(s.paxon.in_sync());
    let frames: Vec<_> = (0..4u8).map(|i| frame(&vec![0xFF - i; 100])).collect();
    s.send(&frames);
    s.run(8_000);
    assert_eq!(s.received, frames);
    s.calibrate(1);
    s.run(200);
    assert_eq!(s.paxon.calibrating(), (3, true));
    s.calibrate(0);
    s.run(15_500);
    assert_eq!(s.paxon.calibrating(), (0, false));
    assert!(s.debug.iter().all(|d| d.contains("Kalibrierung")), "{:?}", s.debug);
    // the extension is not spoken to a host that does not use it
    assert!(!s.from_radio.windows(2).any(|w| w[0] == 0x40 && w[1] == 0xFE & 0x3F));
}
