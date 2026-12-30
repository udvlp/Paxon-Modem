//! Paxon's drivers talk to the finished firmware image, which runs in the emulator.

use devices::pr430::{Mode, Pr430, Radio};
use devices::sixpack::Sixpack;
use devices::tnc::{Protocol, TncParams};
use uvk5v3_paxon_test::{Key, Nor, Setup, frame, tool_answer, tool_packet};

fn params() -> TncParams {
    TncParams { port: "COM9".into(), baudrate: 57600, tx_delay: 25, persistence: 255, slot_time: 1, ..Default::default() }
}

fn on(frequency: u32, mode: Mode) -> Radio {
    Radio { frequency, mode: Some(mode), ..Default::default() }
}

fn start(want: Radio, nor: Nor) -> Setup<Pr430> {
    let mut s = Setup::image(Pr430::new(&params(), want).with_seed(1), nor, true);
    s.run(3000);
    s
}

fn frames(n: u8, len: usize) -> Vec<Vec<u8>> {
    (0..n).map(|i| frame(&vec![i.wrapping_mul(37); len + i as usize])).collect()
}

/// The same frames in the same order; says which instead of printing all bytes.
#[track_caller]
fn same(got: &[Vec<u8>], want: &[Vec<u8>]) {
    let which: Vec<_> = got.iter().map(|g| want.iter().position(|w| w == g)).collect();
    assert_eq!(which, (0..want.len()).map(Some).collect::<Vec<_>>());
}

/// Time and stack: far enough from the limits.
fn report<P: Protocol>(s: &Setup<P>, what: &str) {
    println!(
        "{what}: round {} us, TIM3 {} cycles, stack {} bytes, SCL half {} ns, interrupts {} per mille",
        s.stat(0), s.stat(1), s.stat(2), s.stat(5), s.stat(6)
    );
    assert!(s.stat(2) < 0xA00, "stack {}", s.stat(2));
}

#[test]
fn starts_and_takes_the_settings_of_paxon() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, 43_830_000);
    s.run(500);
    s.screen("start");
    assert!(s.debug.is_empty(), "{:?}", s.debug);
    report(&s, "start");
}

#[test]
fn receives_afsk() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.air_mode(false, 1000.0);
    s.stat_reset();
    let f = frames(5, 120);
    for f in &f {
        s.air_send(f);
    }
    s.run(2500);
    s.screen("receive");
    s.run(5000);
    same(&s.received, &f);
    report(&s, "receive AFSK");
    assert!(s.stat(0) < 10_000);
}

/// The battery gets measured every 2 s, also during a signal: no sample may be missing for it.
#[test]
fn measures_the_battery_during_a_signal() {
    let mut s = start(on(438_300_000, Mode::Fsk), Nor::Factory);
    s.air_mode(true, 300.0);
    let f = frames(40, 200);
    for part in f.chunks(8) {
        for f in part {
            s.air_send(f);
        }
        s.run(2400);
    }
    same(&s.received, &f);
}

#[test]
fn receives_fsk() {
    let mut s = start(on(438_300_000, Mode::Fsk), Nor::Factory);
    s.air_mode(true, 300.0);
    s.stat_reset();
    let f = frames(8, 200);
    for f in &f {
        s.air_send(f);
    }
    s.run(4000);
    same(&s.received, &f);
    report(&s, "receive FSK");
    assert!(s.stat(0) < 10_000);
}

#[test]
fn sends_afsk() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.stat_reset();
    let f = frames(5, 200);
    s.send(&f);
    s.run(1000);
    assert!(s.keyed());
    s.screen("send");
    s.run(12_000);
    assert!(!s.keyed());
    same(&s.heard(), &f);
    assert_eq!(s.paxon.pending(), (0, 0));
    // between 42 at 435 MHz and 45 at 470 MHz
    assert_eq!(s.stat(3), 42, "low power");
    assert!(s.debug.is_empty(), "{:?}", s.debug);
    report(&s, "send AFSK");
}

/// With the settings of a new device. 437.125 MHz: there the high half of the frequency changes within the deviation,
/// which used to matter.
#[test]
fn sends_fsk() {
    for hz in [438_300_000, 437_125_000, 144_837_500] {
        let mut s = start(on(hz, Mode::Fsk), Nor::Factory);
        s.stat_reset();
        let f = frames(7, 250);
        s.send(&f);
        s.run(4000);
        assert!(!s.keyed());
        same(&s.heard(), &f);
        assert_eq!(s.paxon.pending(), (0, 0));
        assert_eq!(s.bk(0x70), 0);
        report(&s, "send FSK");
        assert!(s.stat(1) < 4700, "{} of 5000 cycles", s.stat(1));
    }
}

/// 0 Mode ... 9 FSK9k6 deviation: a step up, and the generators get louder.
#[test]
fn deviation_of_fsk_in_the_menu() {
    let mut s = start(on(438_300_000, Mode::Fsk), Nor::Factory);
    let loudest = |s: &mut Setup<Pr430>| {
        s.send(&frames(1, 100));
        let mut most = 0;
        for _ in 0..1000 {
            s.run(1);
            let r = s.bk(0x70);
            most = most.max(r >> 8 & 0x7F).max(r & 0x7F);
        }
        most
    };
    let before = loudest(&mut s);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 10]);
    s.run(300);
    s.screen("menu");
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Up; 5]);
    s.run(300);
    s.screen("menu-deviation");
    s.keys(&[Key::Exit, Key::Exit]);
    let after = loudest(&mut s);
    println!("gain {before}, 0.5 kHz more: {after}");
    assert!(before > 0 && after > before);
}

/// The time from switching the transmitter on to the frame. Shorter than the start of the transmitter
/// and a few flags (FSK 38 ms, AFSK 54 ms) it does not get.
#[test]
fn keeps_txdelay() {
    for (mode, least) in [(Mode::Fsk, 38), (Mode::Afsk, 54)] {
        let mut took = Vec::new();
        for delay in [0, 6, 12, 25, 60] {
            let params = TncParams { tx_delay: delay, ..params() };
            let paxon = Pr430::new(&params, on(438_300_000, mode)).with_seed(1);
            let mut s = Setup::image(paxon, Nor::Factory, true);
            s.run(3000);
            let f = frames(1, 50);
            s.send(&f);
            let (mut wait, mut ms) = (0, 0);
            while s.bk(0x30) != 0xC3FA {
                s.run(1);
                wait += 1;
                assert!(wait < 1000);
            }
            while s.bk(0x30) == 0xC3FA {
                s.run(1);
                ms += 1;
                assert!(ms < 2000);
            }
            same(&s.heard(), &f);
            took.push(ms - (i32::from(delay) * 10).max(least));
        }
        println!("{mode:?}: the rest takes {took:?} ms");
        let (low, high) = (took.iter().min().unwrap(), took.iter().max().unwrap());
        assert!(high - low <= 3, "{took:?}");
    }
}

/// The clock of the processor is not a crystal: the bits come from the clock of the USB.
#[test]
fn sends_fsk_with_any_clock() {
    for off in [-0.009, 0.007] {
        let mut s = start(on(438_300_000, Mode::Fsk), Nor::Factory);
        s.clock(off, 0);
        s.run(5000);
        let f = frames(7, 250);
        s.send(&f);
        s.run(4000);
        same(&s.heard(), &f);
    }
}

/// The power amplifier gets 10 ms before the first bit.
#[test]
fn waits_for_the_power_amplifier() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.send(&frames(1, 20));
    let mut ms = 0;
    while s.bk(0x36) >> 8 == 0 {
        s.run(1);
        ms += 1;
        assert!(ms < 1000);
    }
    let mut ramp = 0;
    while s.bk(0x50) & 0x8000 != 0 {
        s.run(1);
        ramp += 1;
    }
    assert!((9..=12).contains(&ramp), "{ramp} ms");
}

/// The squelch is open all the time: the battery is measured nevertheless.
#[test]
fn fm_measures_the_battery_during_a_signal() {
    let mut s = start(on(145_500_000, Mode::Fm), Nor::Factory);
    s.air_mode(false, 1000.0);
    for f in frames(4, 250) {
        s.air_send(&f);
    }
    s.run(500);
    s.battery(6.0);
    s.run(2500);
    s.ptt(true);
    s.run(300);
    assert!(!s.keyed());
}

/// The noise gate of the audio path stays off.
#[test]
fn no_noise_gate() {
    let s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    assert_eq!(s.bk(0x28) & 0x100, 0);
}

/// AFC is for speech: with data it runs away on the noise and loses the first frame after a pause.
/// The emulator has no AFC, so this looks at the switch only (REG_73, bit 4 turns it off).
#[test]
fn no_afc_with_data() {
    for (hz, mode, off) in
        [(438_300_000, Mode::Afsk, true), (438_300_000, Mode::Fsk, true), (145_500_000, Mode::Fm, false)]
    {
        let s = start(on(hz, mode), Nor::Factory);
        assert_eq!(s.bk(0x73) & 0x10 != 0, off, "{hz}");
    }
}

/// Traffic in both directions: nothing gets lost, nothing gets stuck.
#[test]
fn both_directions() {
    let mut s = start(on(144_800_000, Mode::Afsk), Nor::Factory);
    s.air_mode(false, 1000.0);
    let (a, b) = (frames(6, 80), frames(6, 90));
    for i in 0..6 {
        s.air_send(&a[i]);
        s.run(300);
        s.send(std::slice::from_ref(&b[i]));
        s.run(3500);
    }
    same(&s.received, &a);
    same(&s.heard(), &b);
    assert_eq!(s.paxon.pending(), (0, 0));
    report(&s, "both directions");
}

#[test]
fn long_queue() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    let f = frames(20, 230);
    s.send(&f);
    s.run(65_000);
    same(&s.heard(), &f);
    assert_eq!(s.paxon.pending(), (0, 0));
    assert!(s.longest_stall < 9_000, "{} ms", s.longest_stall);
}

/// The transmitter stays off, and Paxon hears about it.
fn refuses(nor: Nor, keys: &[Key], hz: u32, volts: f64) {
    let mut s = start(Radio { mode: Some(Mode::Afsk), ..Radio::default() }, nor);
    s.keys(keys);
    s.run(300);
    assert_eq!((s.bk(0x38) | s.bk(0x39) << 16) * 10, hz);
    s.battery(volts);
    s.run(2500);
    s.send(&frames(2, 20));
    for _ in 0..200 {
        s.run(10);
        assert!(!s.keyed());
    }
    assert_eq!(s.paxon.pending(), (0, 0));
    s.calibrate(1);
    for _ in 0..200 {
        s.run(10);
        assert!(!s.keyed());
    }
}

#[test]
fn refuses_out_of_band() {
    use Key::*;
    refuses(Nor::Factory, &[D4, D4, D6, D0, D0, D0, D0], 446_000_000, 7.9);
}
#[test]
fn refuses_shift_out_of_band() {
    use Key::*;
    // the first shift of the menu: -0.6 MHz
    let keys = [D1, D4, D4, D3, Menu, Menu, Down, Down, Down, Menu, Up, Exit, Exit];
    refuses(Nor::Factory, &keys, 144_300_000, 7.9);
}
#[test]
fn refuses_without_calibration() {
    refuses(Nor::Blank, &[], 144_800_000, 7.9);
}
#[test]
fn refuses_flat_battery() {
    refuses(Nor::Factory, &[], 144_800_000, 6.0);
}

#[test]
fn calibrates() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.calibrate(1);
    s.run(500);
    assert_eq!(s.calibrations(), (1, 0));
    assert!(s.keyed());
    s.calibrate(0);
    s.run(16_000);
    assert_eq!(s.calibrations(), (1, 1));
    assert!(!s.keyed());
}

#[test]
fn keeps_its_settings() {
    let mut s = start(on(433_775_000, Mode::Fsk), Nor::Factory);
    s.run(5000);
    assert!(s.stat(4) > 0);
    drop(s);
    let s = start(Radio::default(), Nor::Kept);
    assert_eq!(s.paxon.radio(), (433_775_000, 0, Some(Mode::Fsk)));
}

/// Many changes: the sector gets full, is erased, the last setting counts.
#[test]
fn settings_sector_gets_full() {
    let mut s = start(Radio::default(), Nor::Factory);
    for _ in 0..140 {
        s.keys(&[Key::Up]);
        s.run(3400);
    }
    let f = s.bk(0x38) | s.bk(0x39) << 16;
    assert_eq!(f, 14_480_000 + 140 * 1250);
    assert!(s.stat(4) > 130, "{}", s.stat(4));
    drop(s);
    let s = start(Radio::default(), Nor::Kept);
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, f);
}

/// Short presses while the display is redrawn and the receiver works.
#[test]
fn no_key_gets_lost() {
    // no frequency: Paxon would set it again
    let mut s = start(Radio { mode: Some(Mode::Afsk), ..Radio::default() }, Nor::Factory);
    for i in 0..60 {
        s.key_for(Key::Up, 60);
        s.run(37 * i % 101);
    }
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, 14_480_000 + 60 * 1250);
}

#[test]
fn keys_enter_a_frequency() {
    use Key::*;
    let mut s = start(Radio::default(), Nor::Factory);
    s.keys(&[D4, D3, D8]);
    s.run(200);
    s.screen("entry");
    s.keys(&[D1, D0, D0, D0]);
    s.run(1500);
    assert_eq!(s.paxon.radio().0, 438_100_000);
    // locked
    s.key_for(F, 1500);
    s.keys(&[D4, D3, D3, Menu]);
    s.run(1500);
    s.screen("lock");
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, 43_810_000);
}

#[test]
fn fm_with_ptt() {
    let mut s = start(on(145_500_000, Mode::Fm), Nor::Factory);
    s.ptt(true);
    s.run(300);
    assert!(s.keyed());
    assert_eq!(s.bk(0x30), 0xC1FE);
    s.ptt(false);
    s.run(100);
    assert!(!s.keyed());
    s.screen("fm");
}

/// Paxon sets 2 m on the device, which then sends there.
#[test]
fn takes_two_metres_from_paxon() {
    let mut s = start(on(145_637_500, Mode::Afsk), Nor::Factory);
    s.run(3000);
    assert_eq!(s.paxon.radio(), (145_637_500, 0, Some(Mode::Afsk)));
    assert_eq!(((s.bk(0x39) as u32) << 16 | s.bk(0x38) as u32) * 10, 145_637_500);
    s.screen("two-metres");
    s.send(&frames(1, 40));
    s.run(300);
    assert!(s.keyed());
}

/// The tone of the menu goes with the speech, and only then.
#[test]
fn fm_with_ctcss() {
    let mut s = start(on(145_600_000, Mode::Fm), Nor::Factory);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 6]);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Up; 9]);
    s.run(300);
    s.screen("menu-ctcss");
    s.keys(&[Key::Exit, Key::Exit]);
    s.run(600);
    s.screen("fm-ctcss");
    s.ptt(true);
    s.run(100);
    assert!(s.keyed());
    // 88.5 Hz
    assert_eq!((s.bk(0x51), s.bk(0x07)), (0x9040, 1827));
    assert_eq!((s.bk(0x50), s.bk(0x70)), (0x3B18, 0));
    s.ptt(false);
    s.run(100);
    assert!(!s.keyed());
    assert_eq!(s.bk(0x51), 0);
    // saved, and not with data
    s.run(5000);
    drop(s);
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Kept);
    s.send(&frames(1, 40));
    s.run(300);
    assert!(s.keyed());
    assert_eq!(s.bk(0x51), 0);
    s.run(2000);
    let mut s = {
        drop(s);
        start(on(438_300_000, Mode::Fm), Nor::Kept)
    };
    s.ptt(true);
    s.run(100);
    assert_eq!((s.bk(0x51), s.bk(0x07)), (0x9040, 1827));
}

/// Audio for a modem on the computer: no filters in either direction, always open, no tones. For the host
/// it is FM; everything is as before afterwards.
#[test]
fn soundmodem() {
    let mut s = start(on(145_600_000, Mode::Fm), Nor::Factory);
    s.at_receiver(-120, 70);
    s.run(300);
    assert!(!s.speaker());
    let ptt = |s: &mut Setup<Pr430>, on: bool| {
        s.ptt(on);
        s.run(200);
        assert_eq!(s.keyed(), on);
    };
    let rx = |s: &Setup<Pr430>| [0x43, 0x2B, 0x47, 0x7E, 0x40, 0x19, 0x4B].map(|r| s.bk(r));
    let speech = rx(&s);
    assert_eq!(speech, [0x3028, 0, 0x6142, 0x303E, 0x3516, 0x1041, 0]);
    // a CTCSS tone, for the speech only; then the mode
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 6]);
    s.keys(&[Key::Menu, Key::Up, Key::Menu]);
    s.keys(&[Key::Up; 6]);
    s.keys(&[Key::Menu, Key::Up]);
    s.run(300);
    s.screen("menu-soundmodem");
    s.keys(&[Key::Exit, Key::Exit]);
    s.run(1000);
    s.screen("soundmodem");
    let flat = [0x7E2C, 0x0700, 0x6942, 0xB03E, 0x3516, 0x1041, 0];
    assert_eq!(rx(&s), flat);
    assert!(s.speaker());
    assert_eq!(s.bk(0x73) & 0x10, 0x10);
    assert_eq!(s.paxon.radio(), (145_600_000, 0, Some(Mode::Fm)));
    ptt(&mut s, true);
    let sending = |deviation| [0x31E8, 0x003F, 0x6042, 0xB006, deviation, 0x9041, 0x20];
    assert_eq!(rx(&s), sending(0x3762));
    assert_eq!((s.bk(0x7D), s.bk(0x51), s.bk(0x70), s.bk(0x50), s.bk(0x30)), (0xE97F, 0, 0, 0x3B18, 0xC1FE));
    // no call tone
    for side in [Key::Side1, Key::Side2] {
        s.hold(Some(side));
        s.run(300);
        assert_eq!((s.bk(0x70), s.bk(0x30)), (0, 0xC1FE));
        s.hold(None);
        s.run(100);
    }
    ptt(&mut s, false);
    assert_eq!(rx(&s), flat);
    assert!(s.speaker());
    // the highest deviation; it breaks down above 0xA7F
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 7]);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Up; 30]);
    s.run(300);
    s.screen("menu-soundmodem-level");
    s.keys(&[Key::Exit]);
    ptt(&mut s, true);
    assert_eq!(rx(&s), sending(0x3A62));
    ptt(&mut s, false);
    // 12.5 kHz: half the deviation
    s.keys(&[Key::Up; 5]);
    s.keys(&[Key::Menu, Key::Up, Key::Exit, Key::Exit]);
    s.run(200);
    assert_eq!(s.bk(0x43), 0x4048);
    ptt(&mut s, true);
    assert_eq!((s.bk(0x43), s.bk(0x40)), (0x4048, 0x3962));
    ptt(&mut s, false);
    // frames of the host go nowhere
    s.send(&frames(2, 40));
    for _ in 0..100 {
        s.run(10);
        assert!(!s.keyed());
    }
    assert_eq!(s.paxon.pending(), (0, 0));
    // saved, although the channel is open; FM from the host does not end it, another mode does
    s.run(5000);
    drop(s);
    let s = start(on(145_600_000, Mode::Fm), Nor::Kept);
    assert_eq!((s.bk(0x47), s.speaker()), (0x6942, true));
    drop(s);
    let mut s = start(on(145_600_000, Mode::Afsk), Nor::Kept);
    assert_eq!((s.bk(0x47), s.speaker()), (0x6142, false));
    let f = frames(1, 40);
    s.air_mode(false, 1000.0);
    s.send(&f);
    s.run(3000);
    same(&s.heard(), &f);
    assert_eq!((s.bk(0x40), s.bk(0x19), s.bk(0x4B)), (0x3516, 0x1041, 0));
    drop(s);
    let mut s = start(on(145_600_000, Mode::Fm), Nor::Kept);
    ptt(&mut s, true);
    assert_eq!((s.bk(0x2B), s.bk(0x40), s.bk(0x51)), (0, 0x3516, 0x9040));
}

/// Side key 1 opens the squelch as long as it is down, not when locked.
#[test]
fn side_key_opens_the_squelch() {
    let mut s = start(on(145_600_000, Mode::Fm), Nor::Factory);
    s.at_receiver(-120, 70);
    s.run(500);
    assert!(!s.speaker());
    s.hold(Some(Key::Side1));
    s.run(200);
    assert!(s.speaker() && !s.keyed());
    s.run(3000);
    assert!(s.speaker());
    s.hold(None);
    s.run(200);
    assert!(!s.speaker());
    s.key_for(Key::F, 1500);
    s.hold(Some(Key::Side1));
    s.run(300);
    assert!(!s.speaker());
}

/// Either side key sends the call tone while the PTT key is down, and only then. The flashlight stays as it is.
#[test]
fn fm_call_tone() {
    for side in [Key::Side1, Key::Side2] {
        let mut s = start(on(145_600_000, Mode::Fm), Nor::Factory);
        s.at_receiver(-120, 70);
        let speech = |s: &Setup<Pr430>| {
            assert!(s.keyed() && !s.speaker());
            assert_eq!((s.bk(0x70), s.bk(0x50), s.bk(0x30)), (0, 0x3B18, 0xC1FE));
        };
        let tone = |s: &Setup<Pr430>| {
            assert!(s.keyed() && !s.speaker());
            assert_eq!((s.bk(0x71), s.bk(0x70), s.bk(0x50), s.bk(0x30)), (18068, 0xC200, 0x3B18, 0xC3FA));
        };
        s.ptt(true);
        s.run(200);
        speech(&s);
        for _ in 0..2 {
            s.hold(Some(side));
            s.run(400);
            tone(&s);
            s.screen("call");
            s.hold(None);
            s.run(100);
            speech(&s);
        }
        // the PTT key ends it, whatever the other one does
        s.hold(Some(side));
        s.run(100);
        tone(&s);
        s.ptt(false);
        s.run(200);
        assert!(!s.keyed());
        assert_eq!((s.bk(0x70), s.bk(0x30)), (0, 0xBFF1));
        s.run(500);
        assert!(!s.keyed());
        s.hold(None);
        s.run(200);
        assert!(!s.flashlight() && !s.speaker());
        // locked: speech only
        s.key_for(Key::F, 1500);
        s.ptt(true);
        s.hold(Some(side));
        s.run(300);
        speech(&s);
    }
}

/// With data the side keys never key the transmitter, not even together with the PTT key.
#[test]
fn no_call_tone_with_data() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.ptt(true);
    for side in [Key::Side1, Key::Side2] {
        s.hold(Some(side));
        for _ in 0..50 {
            s.run(10);
            assert!(!s.keyed());
        }
        s.hold(None);
        s.run(100);
    }
}

/// With data it lets one hear the channel, and the frame on its way arrives; a speaker that is on stays on.
#[test]
fn side_key_with_data() {
    let mut s = start(afsk(), Nor::Factory);
    s.air_mode(false, 1000.0);
    let f = frame(&[7; 380]);
    s.air_send(&f);
    s.run(500);
    assert!(!s.speaker());
    s.hold(Some(Key::Side1));
    s.run(200);
    assert!(s.speaker());
    s.hold(None);
    s.run(200);
    assert!(!s.speaker());
    assert!(s.received.is_empty(), "the frame was too short for the test");
    s.run(3000);
    same(&s.received, &[f]);
    s.keys(&[Key::Menu, Key::Down, Key::Down, Key::Down, Key::Down, Key::Menu, Key::Up, Key::Exit, Key::Exit]);
    assert!(s.speaker());
    s.keys(&[Key::Side1]);
    assert!(s.speaker());
}

/// Side key 2: once on, once off, however long it is held; also in the menu, not when locked.
#[test]
fn side_key_switches_the_flashlight() {
    let mut s = start(on(145_600_000, Mode::Fm), Nor::Factory);
    assert!(!s.flashlight());
    s.keys(&[Key::Side2]);
    assert!(s.flashlight() && !s.keyed());
    s.key_for(Key::Side2, 2000);
    assert!(!s.flashlight());
    s.keys(&[Key::Menu, Key::Side2]);
    assert!(s.flashlight());
    s.keys(&[Key::Exit]);
    s.key_for(Key::F, 1500);
    s.keys(&[Key::Side2]);
    assert!(s.flashlight());
}

/// After three minutes the transmitter stays off until the key is let go.
#[test]
fn fm_ends_after_three_minutes() {
    let mut s = start(on(145_500_000, Mode::Fm), Nor::Factory);
    s.ptt(true);
    s.run(179_000);
    assert!(s.keyed());
    s.run(2000);
    for _ in 0..100 {
        s.run(10);
        assert!(!s.keyed());
    }
    s.ptt(false);
    s.run(100);
    s.ptt(true);
    s.run(100);
    assert!(s.keyed());
}

/// Data does not key the transmitter by the PTT key.
#[test]
fn no_ptt_with_data() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.ptt(true);
    s.run(500);
    assert!(!s.keyed());
}

/// No frequency from Paxon: it would set it again after the keys.
fn afsk() -> Radio {
    Radio { mode: Some(Mode::Afsk), ..Radio::default() }
}

fn dcd<P: Protocol>(s: &Setup<P>) -> bool {
    s.state() & 8 != 0
}

/// Tuned away from a signal: the host must not wait for its end.
#[test]
fn dcd_ends_with_the_frequency() {
    let mut s = start(Radio { mode: Some(Mode::Fsk), ..Radio::default() }, Nor::Factory);
    s.air_mode(true, 300.0);
    s.air_only(144_800_000);
    for f in frames(9, 380) {
        s.air_send(&f);
    }
    s.run(1000);
    assert!(dcd(&s));
    s.keys(&[Key::Up]);
    s.run(200);
    assert!(!dcd(&s));
}

/// The firmware goes astray while it sends: the transmitter goes off, the device starts again.
fn silent_after_a_crash(fault: bool) {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.send(&frames(5, 200));
    s.run(1000);
    assert!(s.keyed());
    s.crash(fault);
    s.run_alone(20);
    assert!(!s.keyed());
    s.run_alone(2000);
    assert!(!s.keyed());
    s.run(2000);
    let f = frame(b"after the restart");
    s.air_send(&f);
    s.run(1500);
    same(&s.received, &[f]);
}

#[test]
fn silent_after_a_fault() {
    silent_after_a_crash(true);
}

#[test]
fn silent_after_the_watchdog() {
    silent_after_a_crash(false);
}

/// The squelch opens for a signal, not for noise, however strong: up to 1.3 it went by the level alone, and
/// a real radio was hardly quiet at level 9. The thresholds are those of the calibration, on both bands.
#[test]
fn squelch_tells_noise_from_a_signal() {
    for (hz, band, nor) in [
        (438_300_000, 0, Nor::Factory),
        (145_500_000, 0x60, Nor::Factory),
        (145_500_000, 0, Nor::Blank),
    ] {
        let mut s = start(on(hz, Mode::Fm), nor);
        s.at_receiver(-85, 70);
        s.run(500);
        assert!(s.bk(0x33) & 2 == 0, "{hz}: open without a signal");
        if matches!(nor, Nor::Factory) {
            let c = |i: u32| s.nor(0x1_0000 + band + 16 * i + 3) as u32;
            assert_eq!(s.bk(0x78), c(0) << 8 | c(1));
            assert_eq!(s.bk(0x4F), c(3) << 8 | c(2));
            assert_eq!((s.bk(0x4D), s.bk(0x4E)), (0xA000 | c(4), 0x6F00 | c(5)));
        }
        s.at_receiver(-100, 5);
        s.run(50);
        assert!(s.bk(0x33) & 2 != 0, "{hz}: closed at a signal");
        s.at_receiver(-85, 70);
        s.run(50);
        assert!(s.bk(0x33) & 2 == 0, "{hz}: open after the signal");
    }
}

/// Squelch 0 in FM never closes: that is no reason not to save.
#[test]
fn saves_with_an_open_squelch() {
    let mut s = start(on(145_500_000, Mode::Fm), Nor::Factory);
    s.run(5000);
    let before = s.stat(4);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 5]);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 9]);
    s.keys(&[Key::Exit, Key::Exit]);
    s.run(5000);
    assert!(s.stat(4) > before);
}

/// Somebody else begins in the pause after 30 s: his turn first.
#[test]
fn waits_for_the_channel_after_the_pause() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.air_mode(false, 1000.0);
    // in two parts: Paxon queues 8 KB at most
    let f = frames(24, 230);
    s.send(&f[..14]);
    s.run(15_000);
    s.send(&f[14..]);
    while s.keyed() {
        s.run(1);
    }
    s.run(100);
    let other = frame(&[7; 380]);
    s.air_send(&other);
    for _ in 0..250 {
        s.run(10);
        assert!(!s.keyed());
    }
    s.run(20_000);
    same(&s.received, &[other]);
    same(&s.heard(), &f);
}

/// The answer of the PR430 knows steps of 12.5 kHz only: Paxon gets this one in Hz.
#[test]
fn tells_a_frequency_between_the_steps() {
    use Key::*;
    let mut s = start(afsk(), Nor::Factory);
    s.keys(&[D4, D3, D8, D3, D0, D5, D0]);
    s.run(8000);
    assert_eq!(s.paxon.radio().0, 438_305_000);
}

/// Plugged in again without a program at the port: nothing to say.
#[test]
fn silent_after_a_replug() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.replug(false);
    let said = s.run_alone(10_000);
    assert!(said.is_empty(), "{} bytes", said.len());
    // and as soon as there is one, everything as before
    s.run(2000);
    let f = frames(2, 60);
    s.air_send(&f[0]);
    s.run(1500);
    s.send(&f[1..]);
    s.run(2000);
    same(&s.received, &f[..1]);
    same(&s.heard(), &f[1..]);
}

/// Unplugged while the host was held up: what is in the buffer stays whole.
#[test]
fn replug_with_a_full_buffer() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    let f = frames(20, 230);
    s.send(&f);
    s.run(1500);
    assert!(s.longest_stall > 0);
    s.replug(true);
    s.run(70_000);
    let last = frame(b"after the replug");
    s.send(std::slice::from_ref(&last));
    s.run(3000);
    let heard = s.heard();
    assert_eq!(heard.last(), Some(&last));
    // some went with the cable, none twice or out of order
    let which: Vec<_> = heard[..heard.len() - 1].iter().map(|h| f.iter().position(|f| f == h).unwrap()).collect();
    assert!(which.is_sorted_by(|a, b| a < b), "{which:?}");
    assert!(which.len() > 8, "{which:?}");
}

/// Plugged in while the transmitter runs: its interrupt holds up that of the USB, two events of a request
/// come as one, and all the same none is left without an answer (the emulator insists on it).
#[test]
fn plugged_in_while_sending() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.send(&frames(30, 230));
    s.run(1500);
    // 160 times 5.3 us are a bit, 175 ms are 210 of them
    for _ in 0..160 {
        s.replug(true);
        s.run(175);
        assert!(s.keyed());
    }
    let merged = s.stat(9);
    println!("two events in one interrupt: {merged} times");
    assert!(merged > 0);
}

/// Speaker and shift do not concern the receiver: the frame on its way arrives.
#[test]
fn receives_while_the_menu_is_used() {
    let mut s = start(afsk(), Nor::Factory);
    s.air_mode(false, 1000.0);
    let f = frame(&[7; 380]);
    s.air_send(&f);
    s.run(500);
    // item 4 is the speaker, item 3 the shift
    s.keys(&[Key::Menu, Key::Down, Key::Down, Key::Down, Key::Down, Key::Menu, Key::Up, Key::Exit]);
    assert!(s.speaker());
    s.keys(&[Key::Up, Key::Menu, Key::Up]);
    assert!(s.received.is_empty(), "the frame was too short for the test");
    s.run(3000);
    same(&s.received, &[f]);
    assert_eq!(s.paxon.radio().1, -600_000);
}

#[test]
fn ptt_bounces() {
    let mut s = start(on(145_500_000, Mode::Fm), Nor::Factory);
    for _ in 0..20 {
        s.ptt(true);
        s.run(4);
        s.ptt(false);
        for _ in 0..12 {
            s.run(1);
            assert!(!s.keyed());
        }
    }
    s.ptt(true);
    s.run(100);
    assert!(s.keyed());
    for _ in 0..20 {
        s.ptt(false);
        s.run(4);
        s.ptt(true);
        for _ in 0..12 {
            s.run(1);
            assert!(s.keyed());
        }
    }
    s.ptt(false);
    s.run(50);
    assert!(!s.keyed());
}

/// The processor rests when there is nothing to do.
#[test]
fn sleeps() {
    for (mode, least) in [(Mode::Fm, 700), (Mode::Afsk, 50), (Mode::Fsk, 50)] {
        let mut s = start(on(438_300_000, mode), Nor::Factory);
        s.stat_reset();
        s.run(2000);
        println!("{mode:?}: asleep {} per mille", s.stat(8));
        assert!(s.stat(8) > least);
    }
}

/// Frames that could not be sent are shown once the reason is no longer.
#[test]
fn shows_lost_frames() {
    let mut s = start(afsk(), Nor::Factory);
    let line = |s: &Setup<Pr430>, name| s.screen(name)[4 * 8 * 128..5 * 8 * 128].iter().filter(|p| **p != 0).count();
    assert_eq!(line(&s, "nothing-lost"), 0);
    s.battery(6.0);
    s.run(2500);
    s.send(&frames(2, 20));
    s.run(500);
    s.battery(7.9);
    s.run(3000);
    assert!(line(&s, "lost") > 50);
}

/// Paxon gives a write 10 s, no matter how many frames are in it.
#[test]
fn a_long_write_gets_through() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    let f = frames(28, 230);
    s.send(&f[..16]);
    s.run(3000);
    s.send(&f[16..]);
    s.run(75_000);
    let heard = s.heard();
    println!("longest write {} ms, {} of 28 frames sent", s.longest_write, heard.len());
    assert!(s.longest_write < 9_800);
    assert!(heard.len() >= 20 && heard.iter().all(|h| f.contains(h)));
    // the rest has been reported
    assert_eq!(s.paxon.pending(), (0, 0));
}

/// The queue is full for longer than the 4 s that Paxon waits for the answer to its RESYNC.
#[test]
fn sixpack_stays_in_sync() {
    let mut s = Setup::image(Sixpack::new(&params()).with_seed(1), Nor::Factory, true);
    s.run(1500);
    let f = frames(20, 230);
    s.send(&f);
    for _ in 0..650 {
        s.run(100);
        assert!(s.paxon.in_sync(), "after {} ms", s.ms);
    }
    same(&s.heard(), &f);
}

/// A host that sets no DTR; Paxon's normal 6PACK driver.
#[test]
fn sixpack_without_dtr() {
    let mut s = Setup::image(Sixpack::new(&params()).with_seed(1), Nor::Factory, false);
    s.run(1500);
    assert!(s.paxon.in_sync());
    s.air_mode(false, 1000.0);
    let f = frames(3, 60);
    s.send(&f);
    s.run(4000);
    same(&s.heard(), &f);
    for f in &f {
        s.air_send(f);
    }
    s.run(4000);
    same(&s.received, &f);
}

/// The message that asks for `n` bytes at `at`.
fn read_message(at: u32, n: u8) -> Vec<u8> {
    vec![at as u8, (at >> 8) as u8, n, 0, 1, 2, 3, 4]
}

/// As UV Studio (16 bytes at a time) and k5prog (128) back the calibration up. Neither understands
/// 6PACK: after the first message there is nothing but answers.
#[test]
fn calibration_can_be_backed_up() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.run_alone(300);
    s.stat_reset();
    let (number, rest) = tool_answer(&after_6pack(s.tool(0x0514, &[1, 2, 3, 4], 100)));
    assert_eq!((number, rest.len()), (0x0515, 36));
    assert_eq!(&rest[..16], b"UV-K5-V3 1.9\0\0\0\0");
    for (step, wait) in [(16u8, 20), (128, 60)] {
        for from in [(0x1E00u32, 0x2000u32, 0x10000u32), (0xB000, 0xB200, 0x10000)] {
            for at in (from.0..from.1).step_by(step as usize) {
                let (number, rest) = tool_answer(&s.tool(0x051B, &read_message(at, step), wait));
                assert_eq!(number, 0x051C);
                assert_eq!(rest[..4], [at as u8, (at >> 8) as u8, step, 0]);
                let want: Vec<u8> = (0..step as u32).map(|i| s.nor(from.2 + at - from.0 + i)).collect();
                assert_eq!(rest[4..], want, "{at:04X}");
            }
        }
    }
    assert!(s.run_alone(9000).is_empty());
    report(&s, "backup");
    // Paxon again
    s.run(3000);
    assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
    let f = frames(1, 60);
    s.air_send(&f[0]);
    s.run(2000);
    same(&s.received, &f);
}

/// What came of 6PACK before the program was heard.
fn after_6pack(p: Vec<u8>) -> Vec<u8> {
    let at = p.windows(2).position(|w| w == [0xAB, 0xCD]).expect("an answer");
    p[at..].to_vec()
}

/// Nothing outside the calibration is written, nothing beyond the memory is read, and no byte gets to 6PACK, where E0 keys
/// the transmitter.
#[test]
fn backup_programs_do_no_harm() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.run(5000); // the settings are saved
    let memory = |s: &Setup<Pr430>| (0x10000..0x11000u32).map(|a| s.nor(a)).collect::<Vec<_>>();
    let before = memory(&s);
    s.tool(0x0514, &[1, 2, 3, 4], 100);
    let writes = s.stat(4);
    for at in [0u32, 0x1DF0, 0x2000, 0xB200] {
        let mut m = read_message(at, 16);
        m[3] = 1;
        m.extend([0x55; 16]);
        assert!(s.tool(0x051D, &m, 200).is_empty());
    }
    assert!(s.tool(0x05DD, &[], 200).is_empty());
    for (at, n) in [(0u32, 16u8), (0x1DF8, 16), (0x2000, 16), (0x1FF8, 16), (0xAFF8, 16), (0xB1F8, 16), (0xB200, 16), (0x1E00, 0), (0x1E00, 129)] {
        assert!(s.tool(0x051B, &read_message(at, n), 200).is_empty(), "{at:04X} {n}");
    }
    // every byte once, so E0 is among them; damaged; without an end
    let all: Vec<u8> = (0..=255).collect();
    assert!(s.tool(0x0777, &all, 200).is_empty());
    let mut broken = tool_packet(0x051B, &read_message(0x1E00, 16));
    broken[9] ^= 1;
    s.raw(&broken);
    assert!(s.run_alone(300).is_empty());
    s.raw(&[&[0xAB, 0xCD, 0xFF, 0xFF][..], &[0xE0; 40]].concat());
    assert!(s.run_alone(300).is_empty());
    assert!(!s.keyed());
    // after the gap a new packet counts
    let (number, _) = tool_answer(&s.tool(0x051B, &read_message(0x1E00, 16), 100));
    assert_eq!(number, 0x051C);
    assert_eq!(s.stat(4), writes);
    assert!(memory(&s) == before);
    // without a word of the program 6PACK talks again
    assert!(s.run_alone(14_000).is_empty());
    assert!(!s.run_alone(3000).is_empty());
}

/// Restores it piece by piece as UV Studio does, up to the first without an answer: how many had one.
fn restore(s: &mut Setup<Pr430>, cal: &[u8], at: u32) -> usize {
    tool_answer(&after_6pack(s.tool(0x0514, &[1, 2, 3, 4], 100)));
    for (i, piece) in cal.chunks(16).enumerate() {
        let to = at + 16 * i as u32;
        let mut m = read_message(to, 16);
        m[3] = 1;
        m.extend(piece);
        let answer = s.tool(0x051D, &m, [200, 30, 3000][i.min(1) + i / 31]);
        if answer.is_empty() {
            return i;
        }
        let (number, rest) = tool_answer(&answer);
        assert_eq!((number, &rest[..2]), (0x051E, &[to as u8, (to >> 8) as u8][..]));
    }
    cal.len() / 16
}

/// Around the calibration, itself included.
fn around(s: &Setup<Pr430>) -> Vec<u8> {
    (0x0F000..0x12000u32).map(|a| s.nor(a)).collect()
}

/// A calibration that got lost comes back with UV Studio, the transmitter with it; what lies beside
/// it stays.
#[test]
fn calibration_can_be_restored() {
    for at in [0x1E00, 0xB000] {
        let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
        for a in 0x10200..0x11000u32 {
            s.set_memory(a, a as u8 ^ 0x5A);
        }
        let good = around(&s);
        let cal: Vec<u8> = (0x10000u32..0x10000u32 + 0x200).map(|a| s.nor(a)).collect();
        for a in 0x10000u32..0x10000u32 + 0x200 {
            s.set_memory(a, 0xFF);
        }
        s.crash(true); // starts anew
        s.run(6000);
        s.send(&frames(1, 40));
        s.run(3000);
        assert!(s.heard().is_empty());
        s.allow_restore();
        assert_eq!(restore(&mut s, &cal, at), 32);
        assert!(around(&s) == good);
        report(&s, "restore");
        s.tool(0x05DD, &[], 1000);
        s.run(6000);
        assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
        let f = frames(2, 40);
        s.send(&f);
        s.run(4000);
        same(&s.heard(), &f);
    }
}

/// The same calibration again: no page is touched. The emulator would refuse it.
#[test]
fn restoring_the_same_writes_nothing() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.run(5000); // the settings are saved
    let writes = s.stat(4);
    let cal: Vec<u8> = (0x10000u32..0x10000u32 + 0x200).map(|a| s.nor(a)).collect();
    assert_eq!(restore(&mut s, &cal, 0x1E00), 32);
    assert_eq!(s.stat(4), writes);
}

/// An empty file, one of something else, one without its start, a program that did not say hello:
/// nothing is written (the emulator would refuse it), and 6PACK goes on.
#[test]
fn no_wrong_calibration_gets_written() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.run(5000);
    let before = around(&s);
    let cal: Vec<u8> = (0x10000u32..0x10000u32 + 0x200).map(|a| s.nor(a)).collect();
    assert_eq!(restore(&mut s, &[0xFF; 512], 0x1E00), 31);
    assert_eq!(restore(&mut s, &[0; 512], 0x1E00), 31);
    let text: Vec<u8> = (0..512u32).map(|i| b"6PACK firmware "[i as usize % 15] ^ (i / 7) as u8).collect();
    assert_eq!(restore(&mut s, &text, 0x1E00), 31);
    // the last piece without the first ones
    assert_eq!(restore(&mut s, &cal[16..], 0x1E10), 31);
    let mut m = read_message(0x1E00, 16);
    m[4] = 9; // not the four bytes of the greeting
    m.extend(&cal[..16]);
    assert!(s.tool(0x051D, &m, 100).is_empty());
    // one that says it has more than it has, one across the end
    let mut m = read_message(0x1E00, 32);
    m.extend(&cal[..16]);
    assert!(s.tool(0x051D, &m, 100).is_empty());
    let mut m = read_message(0x1FF0, 32);
    m.extend(&cal[..32]);
    assert!(s.tool(0x051D, &m, 100).is_empty());
    // Paxon comes in between and sends: the collected pieces are gone, its frames are not
    assert_eq!(restore(&mut s, &cal[..256], 0x1E00), 16);
    let f = frames(3, 100);
    s.send(&f);
    s.run(8000);
    same(&s.heard(), &f);
    assert!(around(&s) == before);
}

/// A calibration byte from nowhere (a program that speaks something else, noise on the line): nobody
/// is connected, so the transmitter stays off.
#[test]
fn no_calibration_without_a_host() {
    let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
    s.run_alone(4000);
    s.raw(&[0xE0]);
    for _ in 0..50 {
        s.run_alone(20);
        assert!(!s.keyed());
    }
}

/// Without the cable the port is closed: nothing piles up, nothing counts as lost. The same when the
/// computer sleeps; afterwards the port is open as before.
#[test]
fn unplugged_is_not_connected() {
    let mut s = start(afsk(), Nor::Factory);
    let lit = |s: &Setup<Pr430>, name, line: usize, x: usize| {
        (line * 8 * 128..(line + 1) * 8 * 128).filter(|i| i % 128 >= x && i % 128 < 98).any(|i| s.screen(name)[i] != 0)
    };
    assert!(lit(&s, "plugged-in", 0, 67));
    s.bus_silent(false);
    let f = frames(9, 230);
    for f in &f[..8] {
        s.air_send(f);
        s.run_alone(3000);
    }
    assert!(!lit(&s, "unplugged", 0, 67));
    assert!(!lit(&s, "unplugged", 4, 0));
    s.bus_silent(true);
    s.run(1000);
    s.air_send(&f[8]);
    s.run(3000);
    same(&s.received, &f[8..]);
}

const SETTINGS: [u32; 2] = [0x15000, 0x16000];
const OLD_SETTINGS: u32 = 0x1C8000;

/// AFSK on this frequency as the firmware saves it; `number` None: as version 1.1 did.
fn saved(number: Option<u32>, hz: u32) -> Vec<u8> {
    let mut r = Vec::new();
    r.extend(number.map(u32::to_le_bytes).into_iter().flatten());
    r.extend(hz.to_le_bytes());
    r.extend([0, 0, 0, 0, 240, 0, 0x81, 0x10, 0, 0, 3, 66, 0, 0, 1, 0]);
    r.resize(28, 0);
    let mut crc = 0xFFFFu16;
    for b in &r {
        crc ^= *b as u16;
        for _ in 0..8 {
            crc = crc >> 1 ^ if crc & 1 != 0 { 0x8408 } else { 0 };
        }
    }
    let magic: u16 = if number.is_some() { 0x5336 } else { 0x5036 };
    [&magic.to_le_bytes()[..], &crc.to_le_bytes(), &r].concat()
}

fn put(s: &mut Setup<Pr430>, at: u32, bytes: &[u8]) {
    for (i, b) in bytes.iter().enumerate() {
        s.set_memory(at + i as u32, *b);
    }
}

fn frequency(s: &Setup<Pr430>) -> u32 {
    (s.bk(0x38) | s.bk(0x39) << 16) * 10
}

/// Switched off while a full sector is erased: the settings before count. And what takes that long is
/// no loss of samples.
#[test]
fn settings_survive_a_power_cut() {
    for full in [0, 1] {
        let mut s = start(Radio::default(), Nor::Factory);
        for i in 0..128 {
            put(&mut s, SETTINGS[full] + 32 * i, &saved(Some(1000 + i), 433_000_000 + 12_500 * i));
            put(&mut s, SETTINGS[1 - full] + 32 * i, &saved(Some(500 + i), 145_000_000));
        }
        let before = 433_000_000 + 12_500 * 127;
        s.crash(false);
        s.run(6000);
        assert_eq!(frequency(&s), before);
        s.keys(&[Key::Up]);
        let mut ms = 0;
        while s.nor(SETTINGS[1 - full]) != 0xFF {
            s.run(1);
            ms += 1;
            assert!(ms < 6000);
        }
        assert_eq!(frequency(&s), before + 12_500);
        s.crash(false);
        s.run(6000);
        assert_eq!(frequency(&s), before);
        s.keys(&[Key::Up, Key::Up]);
        s.run(6000);
        let lost = s.screen("saved")[4 * 8 * 128..5 * 8 * 128].iter().any(|p| *p != 0);
        assert!(!lost);
        s.crash(false);
        s.run(6000);
        assert_eq!(frequency(&s), before + 25_000);
    }
}

/// The settings of version 1.1 move to the new place; the old one is not written.
#[test]
fn takes_over_old_settings() {
    let mut s = start(Radio::default(), Nor::Factory);
    s.run(5000);
    put(&mut s, OLD_SETTINGS, &saved(None, 433_100_000));
    put(&mut s, OLD_SETTINGS + 32, &saved(None, 433_200_000));
    s.crash(false);
    s.run(8000);
    assert_eq!(frequency(&s), 433_200_000);
    put(&mut s, OLD_SETTINGS, &[0xFF; 64]);
    s.crash(false);
    s.run(6000);
    assert_eq!(frequency(&s), 433_200_000);
}

/// Power cut while the calibration is restored: what lies behind it in the sector comes back with the
/// next start, the calibration itself at the latest with the next attempt.
#[test]
fn interrupted_restore_loses_nothing() {
    for written in [false, true] {
        let mut s = start(on(438_300_000, Mode::Afsk), Nor::Factory);
        s.run(5000);
        for a in 0x10200..0x11000u32 {
            s.set_memory(a, a as u8 & 0x7F);
        }
        let good = around(&s);
        let cal: Vec<u8> = (0x10000u32..0x10200).map(|a| s.nor(a)).collect();
        s.set_memory(0x10000, !cal[0]);
        s.allow_restore();
        assert_eq!(restore(&mut s, &cal[..496], 0x1E00), 31);
        let mut m = read_message(0x1E00 + 496, 16);
        m[3] = 1;
        m.extend(&cal[496..]);
        s.raw(&tool_packet(0x051D, &m));
        let mut ms = 0;
        while s.nor(0x10F00 + 0x55) != 0xFF || (written && s.nor(0x10300 + 0x55) == 0xFF) {
            s.run_alone(1);
            ms += 1;
            assert!(ms < 3000);
        }
        s.crash(false);
        s.run(6000);
        assert!(around(&s)[0x1200..] == good[0x1200..]);
        if !written {
            assert!(around(&s) != good);
            assert_eq!(restore(&mut s, &cal, 0x1E00), 32);
        }
        assert!(around(&s) == good);
        s.crash(false);
        s.run(6000);
        assert!(around(&s) == good);
        assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
    }
}

/// Paxon at the programming cable, nothing at the USB.
fn cable(want: Radio, nor: Nor, baud: u32) -> Setup<Pr430> {
    let mut s = Setup::cable(Pr430::new(&params(), want).with_seed(1), nor, baud);
    s.run(3000);
    s
}

/// Item 11 of the menu, `steps` up.
fn change_baud<P: Protocol>(s: &mut Setup<P>, steps: usize) {
    s.keys(&[Key::Menu, Key::Up, Key::Up, Key::Menu]);
    s.keys(&vec![Key::Up; steps]);
    s.run(300);
    s.screen("menu-baud");
    s.keys(&[Key::Exit, Key::Down, Key::Down, Key::Exit]);
}

/// Everything that goes over the USB goes over the programming cable as well.
#[test]
fn cable_works_like_the_usb() {
    for (mode, noise, ms) in [(Mode::Afsk, 1000.0, 14_000), (Mode::Fsk, 300.0, 5000)] {
        let mut s = cable(on(438_300_000, mode), Nor::Factory, 57600);
        assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(mode)));
        s.air_mode(mode == Mode::Fsk, noise);
        s.screen("cable");
        s.stat_reset();
        let f = frames(5, 200);
        s.send(&f);
        s.run(ms);
        same(&s.heard(), &f);
        assert_eq!(s.paxon.pending(), (0, 0));
        for f in &f {
            s.air_send(f);
        }
        s.run(ms);
        same(&s.received, &f);
        assert!(s.debug.is_empty(), "{:?}", s.debug);
        report(&s, "cable");
        assert!(s.stat(0) < 20_000);
    }
}

/// Every rate of the menu with Paxon's 6PACK driver; it is used when the item is left, and kept.
#[test]
fn cable_with_every_baud_rate() {
    for (steps, baud) in [57600, 38400, 19200, 9600].into_iter().enumerate() {
        let new = || Sixpack::new(&params()).with_seed(1);
        let mut s = Setup::cable(new(), Nor::Factory, 57600);
        s.run(1500);
        assert!(s.paxon.in_sync());
        if steps > 0 {
            change_baud(&mut s, steps);
            s.run(5000);
            assert!(!s.paxon.in_sync());
        }
        drop(s);
        let mut s = Setup::cable(new(), if steps > 0 { Nor::Kept } else { Nor::Factory }, baud);
        s.run(1500);
        assert!(s.paxon.in_sync(), "{baud}");
        s.air_mode(false, 1000.0);
        let f = frames(3, 60);
        s.send(&f);
        s.run(4000);
        same(&s.heard(), &f);
        for f in &f {
            s.air_send(f);
        }
        s.run(4000);
        same(&s.received, &f);
    }
}

/// The serial line cannot hold Paxon back: what finds no room is reported at once, and nobody waits for it.
#[test]
fn cable_with_a_full_queue() {
    let mut s = cable(on(438_300_000, Mode::Afsk), Nor::Factory, 57600);
    let f = frames(28, 230);
    s.send(&f);
    s.run(60_000);
    let heard = s.heard();
    println!("{} of 28 frames sent", heard.len());
    assert!(heard.len() >= 16 && heard.iter().all(|h| f.contains(h)));
    assert_eq!(s.paxon.pending(), (0, 0));
    let last = frame(b"after the queue");
    s.send(std::slice::from_ref(&last));
    s.run(2000);
    same(&s.heard(), &[last]);
}

/// The key and the data of the host share a line: data must not key the transmitter, and the key
/// works in between.
#[test]
fn data_does_not_look_like_the_key() {
    let mut s = cable(on(145_500_000, Mode::Fm), Nor::Factory, 57600);
    for baud in [57600, 9600] {
        if baud == 9600 {
            change_baud(&mut s, 3);
            s.host_baud(baud);
            s.run(2000);
        }
        for _ in 0..5 {
            // refused in FM, but on the line all the same
            s.send(&[frame(&[0; 300])]);
            for _ in 0..60 {
                s.run(10);
                assert!(!s.keyed());
            }
        }
        assert_eq!(s.paxon.pending(), (0, 0));
        s.ptt(true);
        s.run(200);
        assert!(s.keyed());
        s.ptt(false);
        s.run(200);
        assert!(!s.keyed());
    }
}

/// Without a host the line stays silent: a headset may be plugged in.
#[test]
fn cable_is_silent_without_a_host() {
    let mut s = Setup::cable(Pr430::new(&params(), Radio::default()).with_seed(1), Nor::Factory, 57600);
    assert!(s.run_alone(3000).is_empty());
    // what the key makes on the line
    s.raw(&[0, 0xFF, 0x80, 0]);
    assert!(s.run_alone(3000).is_empty());
    s.run(2000);
    assert!(!s.from_radio.is_empty());
}

/// From the cable to the USB and back, without switching the radio off.
#[test]
fn usb_goes_before_the_cable() {
    let mut s = cable(afsk(), Nor::Factory, 57600);
    let f = frames(4, 60);
    s.send(&f[..1]);
    s.run(2000);
    s.replug(true);
    s.run(3000);
    s.send(&f[1..2]);
    s.run(2000);
    s.air_send(&f[3]);
    s.run(2000);
    s.bus_silent(false);
    s.host_baud(57600);
    s.run(3000);
    s.send(&f[2..3]);
    s.run(2000);
    same(&s.heard(), &f[..3]);
    same(&s.received, &f[3..]);
}

/// Over the cable there is no clock to measure the bits of FSK 9600 with: the last one from the USB counts.
#[test]
fn cable_keeps_the_clock_of_the_usb() {
    for off in [-0.009, 0.007] {
        let ask = |s: &mut Setup<Pr430>, off| {
            s.clock(off, 0);
            s.run(1000);
            let f = frames(7, 250);
            s.send(&f);
            s.run(4000);
            s.heard().iter().filter(|h| f.contains(h)).count()
        };
        let mut s = cable(on(438_300_000, Mode::Fsk), Nor::Factory, 57600);
        println!("clock {off}, never measured: {} of 7 frames", ask(&mut s, off));
        drop(s);
        let mut s = start(on(438_300_000, Mode::Fsk), Nor::Factory);
        s.clock(off, 0);
        s.run(9000);
        drop(s);
        let mut s = cable(on(438_300_000, Mode::Fsk), Nor::Kept, 57600);
        assert_eq!(ask(&mut s, off), 7);
    }
}

/// The calibration can be backed up over the cable too.
#[test]
fn calibration_over_the_cable() {
    let mut s = cable(on(438_300_000, Mode::Afsk), Nor::Factory, 57600);
    s.run_alone(300);
    let (number, _) = tool_answer(&after_6pack(s.tool(0x0514, &[1, 2, 3, 4], 100)));
    assert_eq!(number, 0x0515);
    let (number, rest) = tool_answer(&s.tool(0x051B, &read_message(0x1E00, 128), 100));
    assert_eq!(number, 0x051C);
    let want: Vec<u8> = (0..128).map(|i| s.nor(0x10000 + i)).collect();
    assert_eq!(rest[4..], want);
}
