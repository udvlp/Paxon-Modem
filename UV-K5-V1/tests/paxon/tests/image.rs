//! Paxon's drivers talk to the finished firmware image, which runs in the emulator.

use devices::pr430::{Mode, Pr430, Radio};
use devices::sixpack::Sixpack;
use devices::tnc::{Protocol, TncParams};
use uvk5v1_paxon_test::{Key, Memory, Setup, frame, fx25, tool_answer, tool_packet};

fn params() -> TncParams {
    TncParams { port: "COM9".into(), baudrate: 57600, tx_delay: 25, persistence: 255, slot_time: 1, ..Default::default() }
}

fn on(frequency: u32, mode: Mode) -> Radio {
    Radio { frequency, mode: Some(mode), ..Default::default() }
}

fn start(want: Radio, memory: Memory) -> Setup<Pr430> {
    let mut s = Setup::image(Pr430::new(&params(), want).with_seed(1), memory, 57600);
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
        "{what}: round {} us, interrupt {} cycles, stack {} bytes, SCL half {} ns",
        s.stat(0), s.stat(1), s.stat(2), s.stat(5)
    );
    assert!(s.stat(2) < 0x500, "stack {}", s.stat(2));
}

#[test]
fn starts_and_takes_the_settings_of_paxon() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    assert_eq!(s.paxon.radio(), (438_300_000, 0, Some(Mode::Afsk)));
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, 43_830_000);
    s.run(500);
    s.screen("start");
    assert!(s.debug.is_empty(), "{:?}", s.debug);
    report(&s, "start");
}

#[test]
fn sends_afsk() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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

/// The power amplifier gets 10 ms before the first bit.
#[test]
fn waits_for_the_power_amplifier() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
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

/// Traffic in both directions: nothing gets lost, nothing gets stuck.
#[test]
fn both_directions() {
    let mut s = start(on(144_800_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    let f = frames(20, 230);
    s.send(&f);
    s.run(65_000);
    same(&s.heard(), &f);
    assert_eq!(s.paxon.pending(), (0, 0));
}

/// The transmitter stays off, and Paxon hears about it.
fn refuses(memory: Memory, keys: &[Key], hz: u32, volts: f64) {
    let mut s = start(Radio { mode: Some(Mode::Afsk), ..Radio::default() }, memory);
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
    refuses(Memory::Factory, &[D4, D4, D6, D0, D0, D0, D0], 446_000_000, 7.9);
}
#[test]
fn refuses_shift_out_of_band() {
    use Key::*;
    // the first shift of the menu: -0.6 MHz
    let keys = [D1, D4, D4, D3, Menu, Menu, Down, Down, Down, Menu, Up, Exit, Exit];
    refuses(Memory::Factory, &keys, 144_300_000, 7.9);
}
#[test]
fn refuses_without_calibration() {
    refuses(Memory::Blank, &[], 144_800_000, 7.9);
}
#[test]
fn refuses_flat_battery() {
    refuses(Memory::Factory, &[], 144_800_000, 6.0);
}

#[test]
fn calibrates() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(on(433_775_000, Mode::Fm), Memory::Factory);
    s.run(5000);
    assert!(s.stat(4) > 0);
    drop(s);
    let s = start(Radio::default(), Memory::Kept);
    assert_eq!(s.paxon.radio(), (433_775_000, 0, Some(Mode::Fm)));
}

/// Short presses while the display is redrawn and the receiver works.
#[test]
fn no_key_gets_lost() {
    // no frequency: Paxon would set it again
    let mut s = start(Radio { mode: Some(Mode::Afsk), ..Radio::default() }, Memory::Factory);
    for i in 0..60 {
        s.key_for(Key::Up, 60);
        s.run(37 * i % 101);
    }
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, 14_480_000 + 60 * 1250);
}

#[test]
fn keys_enter_a_frequency() {
    use Key::*;
    let mut s = start(Radio::default(), Memory::Factory);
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
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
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
    let mut s = start(on(145_637_500, Mode::Afsk), Memory::Factory);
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
    let mut s = start(on(145_600_000, Mode::Fm), Memory::Factory);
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
    assert_eq!((s.bk(0x51), s.bk(0x07)), (0x904A, 1827));
    assert_eq!((s.bk(0x50), s.bk(0x70)), (0x3B20, 0));
    s.ptt(false);
    s.run(100);
    assert!(!s.keyed());
    assert_eq!(s.bk(0x51), 0);
    // saved, and not with data
    s.run(5000);
    drop(s);
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Kept);
    s.send(&frames(1, 40));
    s.run(300);
    assert!(s.keyed());
    assert_eq!(s.bk(0x51), 0);
    s.run(2000);
    let mut s = {
        drop(s);
        start(on(438_300_000, Mode::Fm), Memory::Kept)
    };
    s.ptt(true);
    s.run(100);
    assert_eq!((s.bk(0x51), s.bk(0x07)), (0x904A, 1827));
}

/// Side key 1 opens the squelch as long as it is down, not when locked.
#[test]
fn side_key_opens_the_squelch() {
    let mut s = start(on(145_600_000, Mode::Fm), Memory::Factory);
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
        let mut s = start(on(145_600_000, Mode::Fm), Memory::Factory);
        s.at_receiver(-120, 70);
        let speech = |s: &Setup<Pr430>| {
            assert!(s.keyed() && !s.speaker());
            assert_eq!((s.bk(0x70), s.bk(0x50), s.bk(0x30)), (0, 0x3B20, 0xC1FE));
        };
        let tone = |s: &Setup<Pr430>| {
            assert!(s.keyed() && !s.speaker());
            assert_eq!((s.bk(0x71), s.bk(0x70), s.bk(0x50), s.bk(0x30)), (18068, 0xC200, 0x3B20, 0xC3FA));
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(afsk(), Memory::Factory);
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
    let mut s = start(on(145_600_000, Mode::Fm), Memory::Factory);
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
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(afsk(), Memory::Factory);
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.send(&frames(5, 200));
    s.run(1000);
    assert!(s.keyed());
    s.crash(fault);
    // our watchdog waits for 2 s
    s.run_alone(if fault { 20 } else { 2050 });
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

/// The squelch opens for a signal, not for noise, however strong: up to 1.3 it went by the level alone. The
/// thresholds are those of the calibration, on both bands.
#[test]
fn squelch_tells_noise_from_a_signal() {
    for (hz, band, memory) in [
        (438_300_000, 0, Memory::Factory),
        (145_500_000, 0x60, Memory::Factory),
        (145_500_000, 0, Memory::Blank),
    ] {
        let mut s = start(on(hz, Mode::Fm), memory);
        s.at_receiver(-85, 70);
        s.run(500);
        assert!(!s.speaker() && s.bk(0x33) & 1 == 0, "{hz}: open without a signal");
        if matches!(memory, Memory::Factory) {
            let c = |i: u32| s.eeprom(0x1E00 + band + 16 * i + 3) as u32;
            assert_eq!(s.bk(0x78), c(0) << 8 | c(1));
            assert_eq!(s.bk(0x4F), c(3) << 8 | c(2));
            assert_eq!((s.bk(0x4D), s.bk(0x4E)), (0xA000 | c(4), 0x6F00 | c(5)));
        }
        s.at_receiver(-100, 5);
        s.run(50);
        assert!(s.speaker() && s.bk(0x33) & 1 != 0, "{hz}: closed at a signal");
        s.at_receiver(-85, 70);
        s.run(50);
        assert!(!s.speaker() && s.bk(0x33) & 1 == 0, "{hz}: open after the signal");
    }
}

/// A new level in the menu counts at once.
#[test]
fn squelch_follows_the_menu() {
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
    let before = s.bk(0x78);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 5]);
    s.keys(&[Key::Menu, Key::Up]);
    s.run(100);
    assert_eq!(s.bk(0x78), before + 0x0303);
}

/// AFC is for FM: with data it runs away on the noise in the V3 and loses the first frame after a pause.
/// The emulator has no AFC, so this looks at the switch only (REG_73, bit 4 turns it off).
#[test]
fn no_afc_with_data() {
    for (hz, mode, off) in [(438_300_000, Mode::Afsk, true), (145_500_000, Mode::Fm, false)] {
        let s = start(on(hz, mode), Memory::Factory);
        assert_eq!(s.bk(0x73) & 0x10 != 0, off, "{hz}");
    }
}

/// Squelch 0 in FM never closes: that is no reason not to save.
#[test]
fn saves_with_an_open_squelch() {
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    let mut s = start(afsk(), Memory::Factory);
    s.keys(&[D4, D3, D8, D3, D0, D5, D0]);
    s.run(8000);
    assert_eq!(s.paxon.radio().0, 438_305_000);
}

/// Speaker and shift do not concern the receiver: the frame on its way arrives.
#[test]
fn receives_while_the_menu_is_used() {
    let mut s = start(afsk(), Memory::Factory);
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
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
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
    for (mode, least) in [(Mode::Fm, 600), (Mode::Afsk, 300)] {
        let mut s = start(on(438_300_000, mode), Memory::Factory);
        s.stat_reset();
        s.run(2000);
        println!("{mode:?}: asleep {} per mille", s.stat(8));
        assert!(s.stat(8) > least);
    }
}

/// Frames that could not be sent are shown once the reason is no longer.
#[test]
fn shows_lost_frames() {
    let mut s = start(afsk(), Memory::Factory);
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

/// The queue is full for longer than the 4 s that Paxon waits for the answer to its RESYNC.
#[test]
fn sixpack_stays_in_sync() {
    let mut s = Setup::image(Sixpack::new(&params()).with_seed(1), Memory::Factory, 57600);
    s.run(1500);
    let f = frames(20, 230);
    s.send(&f);
    for _ in 0..650 {
        s.run(100);
        assert!(s.paxon.in_sync(), "after {} ms", s.ms);
    }
    same(&s.heard(), &f);
}

/// To item `n` of the menu and `steps` on (+) or back (-).
fn menu(s: &mut Setup<Pr430>, n: usize, steps: i32) {
    s.keys(&[Key::Menu]);
    s.keys(&vec![Key::Down; n]);
    s.keys(&[Key::Menu]);
    s.keys(&vec![if steps < 0 { Key::Down } else { Key::Up }; steps.unsigned_abs() as usize]);
    s.run(300);
    s.screen(&format!("menu-{n}"));
    s.keys(&[Key::Exit, Key::Exit]);
}
const CTCSS: usize = 6;
const SOUND_LEVEL: usize = 7;
const AFSK_RX: usize = 10;
const BAUD: usize = 11;
const ITEMS: usize = 13;

/// One after the other with pauses, so that every one needs its own start of the receiver. Returns
/// how many arrived.
fn receive_single(s: &mut Setup<Pr430>, n: u8, len: usize) -> usize {
    let f = frames(n, len);
    for f in &f {
        s.air_send(f);
        s.run(400 + (len as u64 + 80) * 8 * 1000 / 1200 + 1300);
    }
    assert!(s.received.iter().all(|r| f.contains(r)));
    println!("{} of {n} frames, {} sync words, {} from noise", s.received.len(), s.stat(6), s.stat(7));
    s.received.len()
}

#[test]
fn receives_afsk() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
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
    // the FIFO of the chip holds 53 ms, half of them after the interrupt
    assert!(s.stat(0) < 20_000);
}

/// Whatever phase the bit clock of the chip has, one of the two streams fits. A model, not the chip.
#[test]
fn receives_afsk_single_frames() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    let n = receive_single(&mut s, 40, 60);
    assert!(s.stat(7) > 5, "too few sync words from noise for the test");
    assert!(n >= 38, "{n}");
}

/// Long frames of stations whose clocks are off. At 130 ppm and more against the chip (-100 here) the
/// model loses most of the longest ones: both streams meet an edge on the way.
#[test]
fn receives_afsk_from_other_clocks() {
    for ppm in [-50.0, 0.0, 50.0, 100.0] {
        let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
        s.air_noise(0.05, ppm);
        let n = receive_single(&mut s, 12, 340);
        println!("{ppm} ppm: {n}");
        assert!(n >= 11, "{n}");
    }
}

#[test]
fn receives_afsk_with_one_sample() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    menu(&mut s, AFSK_RX, 1);
    assert_eq!((s.bk(0x58), s.bk(0x72)), (0x33C3, 0x3065));
    let n = receive_single(&mut s, 40, 60);
    assert!(n >= 20, "{n}");
}

/// Damages `n` bytes of the block, evenly spread, the first ones in the frame.
fn damage(bits: &mut [u8], n: usize) {
    let size = bits.len() / 8 - 8;
    for i in 0..n {
        bits[(8 + 3 + i * (size - 3) / n) * 8 + i % 8] ^= 1;
    }
}

/// Blocks of FX.25 of every size, by both ways to shorten them: as many wrong bytes as the code can
/// correct, some bits of the tag as well. Each frame arrives once, a good block too; with one wrong
/// byte more nothing arrives.
#[test]
fn receives_fx25() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.air_noise(0.01, -100.0);
    let mut want = Vec::new();
    s.stat_reset();
    for behind in [true, false] {
        for len in [8, 38, 100, 160, 190, 206] {
            for more in [None, Some(0), Some(1)] {
                let f = frame(&vec![b'A' + more.map_or(2, |m| m as u8) + 32 * behind as u8; len]);
                let (mut bits, check) = fx25(&f, behind);
                if let Some(m) = more {
                    damage(&mut bits, check / 2 + m);
                    for i in [3, 17, 30, 44, 60] {
                        bits[i] ^= 1;
                    }
                }
                if more != Some(1) {
                    want.push(f);
                }
                s.air_bits(&bits);
                s.run(bits.len() as u64 * 1000 / 1200 + 1500);
            }
        }
    }
    same(&s.received, &want);
    report(&s, "receive FX.25");
}

/// The correction takes its time, twice when both streams need it: nothing is lost meanwhile. (The
/// emulator stops when the FIFO of the chip overflows.)
#[test]
fn receives_fx25_without_a_pause() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.air_noise(0.01, -100.0);
    let mut all = Vec::new();
    let f: Vec<_> = (0..4u8).map(|i| frame(&vec![i; 160])).collect();
    for (i, f) in f.iter().enumerate() {
        let (mut bits, check) = fx25(f, false);
        damage(&mut bits, check / 2 + usize::from(i == 1));
        all.extend(bits);
    }
    s.stat_reset();
    s.air_bits(&all);
    s.run(all.len() as u64 * 1000 / 1200 + 1500);
    report(&s, "receive FX.25 without a pause");
    println!("{} of 3 frames", s.received.len());
    assert!(s.stat(0) < 20_000);
    // the window of the chip may end on the way, see receives_long_transmissions
    assert!(s.received.len() >= 2 && s.received.iter().all(|r| f.contains(r) && *r != f[1]));
}

/// The longest frame, and one right after the other, 27 s: the window of the chip, 6.8 s, has to go on. All the while
/// the interrupt of its FIFO comes twice now and then.
#[test]
fn receives_long_transmissions() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    let mut f = Vec::new();
    for i in 0..10u8 {
        f.push(frame(&[i; 380]));
        s.air_send(&f[i as usize]);
    }
    s.run(30_000);
    same(&s.received, &f);
    println!("{} interrupts came twice", s.stat(9));
    assert!(s.stat(9) > 0);
}

/// Seven frames in a row as with Maxframe 7, whatever part of the window noise has used up before.
#[test]
fn receives_seven_frames_in_a_row() {
    for run in 0..8 {
        let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
        s.run(run * 270);
        let f = frames(7, 230);
        for f in &f {
            s.air_send(f);
        }
        s.run(15_000);
        same(&s.received, &f);
    }
}

/// 28 frames of 230 bytes at once, more than there is room for: nothing stops the host. What did
/// not fit has been reported.
#[test]
fn too_much_at_once() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    let f = frames(28, 230);
    s.send(&f[..16]);
    s.run(3000);
    s.send(&f[16..]);
    s.run(75_000);
    let heard = s.heard();
    println!("longest write {} ms, {} of 28 frames sent", s.longest_write, heard.len());
    assert!(s.longest_write < 3_000);
    assert!(heard.len() >= 25 && heard.iter().all(|h| f.contains(h)));
    assert_eq!(s.paxon.pending(), (0, 0));
}

/// FSK 9600 is not possible: the radio stays with AFSK, says so, and works. Paxon asks for it again
/// and again and shows in turn what it wants and what it is told.
#[test]
fn refuses_fsk() {
    let mut s = start(on(438_300_000, Mode::Fsk), Memory::Factory);
    let mut told = false;
    for _ in 0..500 {
        s.run(20);
        told |= s.paxon.radio() == (438_300_000, 0, Some(Mode::Afsk));
    }
    assert!(told);
    assert_eq!(s.bk(0x58) & 1, 1);
    let f = frames(2, 40);
    s.air_send(&f[0]);
    s.run(1500);
    s.send(&f[1..]);
    s.run(2000);
    same(&s.received, &f[..1]);
    same(&s.heard(), &f[1..]);
}

/// The key and the data of the host share a line: data must not key the transmitter, and the key
/// works in between.
#[test]
fn data_does_not_look_like_the_key() {
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
    for baud in [57600, 9600] {
        if baud == 9600 {
            menu(&mut s, BAUD, -1);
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

/// Audio for a modem on the computer: no filters, always open, no tones. For the host it is FM; back to
/// speech as before.
#[test]
fn soundmodem() {
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
    let ptt = |s: &mut Setup<Pr430>, on: bool| {
        s.ptt(on);
        s.run(200);
        assert_eq!(s.keyed(), on);
    };
    s.run(200);
    assert!(!s.speaker());
    assert_eq!((s.bk(0x2B), s.bk(0x47), s.bk(0x7E)), (0, 0x6142, 0x302E));
    // the menu begins where it was left
    menu(&mut s, CTCSS, 1);
    menu(&mut s, ITEMS - CTCSS, 1);
    s.run(1000);
    s.screen("soundmodem");
    assert!(s.speaker());
    assert_eq!((s.bk(0x2B), s.bk(0x47), s.bk(0x7E)), (0x0707, 0x6140, 0x3000));
    assert_eq!(s.paxon.radio(), (145_500_000, 0, Some(Mode::Fm)));
    ptt(&mut s, true);
    assert_eq!((s.bk(0x2B), s.bk(0x47), s.bk(0x7E), s.bk(0x40)), (0x0707, 0x2041, 0xB000, 0x3762));
    assert_eq!(s.bk(0x51), 0);
    // no call tone
    for side in [Key::Side1, Key::Side2] {
        s.hold(Some(side));
        s.run(300);
        assert_eq!((s.bk(0x70), s.bk(0x30)), (0, 0xC1FE));
        s.hold(None);
        s.run(100);
    }
    ptt(&mut s, false);
    // The highest step stays below 0xA7F, where the deviation would break down
    menu(&mut s, SOUND_LEVEL, 40);
    ptt(&mut s, true);
    assert_eq!(s.bk(0x40), 0x3A62);
    ptt(&mut s, false);
    // saved, and FM from the host does not end it
    s.run(5000);
    drop(s);
    let mut s = start(on(145_500_000, Mode::Fm), Memory::Kept);
    assert_eq!((s.bk(0x47), s.speaker()), (0x6140, true));
    menu(&mut s, 0, -1);
    ptt(&mut s, true);
    assert_eq!((s.bk(0x2B), s.bk(0x47), s.bk(0x7E), s.bk(0x40)), (0, 0x6042, 0x302E, 0x34D0));
    assert_eq!((s.bk(0x19), s.bk(0x4B), s.bk(0x51)), (0x1041, 0, 0x904A));
    ptt(&mut s, false);
    // another mode of the host does
    menu(&mut s, 0, 1);
    s.run(5000);
    assert_eq!(s.bk(0x47), 0x6140);
    drop(s);
    let s = start(on(145_500_000, Mode::Afsk), Memory::Kept);
    assert_eq!((s.bk(0x2B), s.bk(0x47), s.speaker()), (0, 0x6142, false));
}

/// Up to 1.6 the sound modem was a setting of FM.
#[test]
fn flat_audio_of_older_versions() {
    for (mode, flat, af) in [(0x10u8, 1u8, 0x6140), (0x10, 0, 0x6142), (0x81, 1, 0x6142)] {
        let mut s = start(on(145_500_000, Mode::Fm), Memory::Factory);
        let mut r = Vec::new();
        r.extend(1000u32.to_le_bytes());
        r.extend(145_500_000u32.to_le_bytes());
        r.extend([0, 0, 0, 0, mode, 0x10, 0, 0, 3, 0, flat, 20, 66, 0, 0, 0, 1, 0, 0, 0]);
        let mut crc = 0xFFFFu16;
        for b in &r {
            crc ^= *b as u16;
            for _ in 0..8 {
                crc = crc >> 1 ^ if crc & 1 != 0 { 0x8408 } else { 0 };
            }
        }
        let r = [&0x5136u16.to_le_bytes()[..], &crc.to_le_bytes(), &r].concat();
        assert_eq!(r.len(), 32);
        for (i, b) in r.iter().enumerate() {
            s.set_memory(0x1D80 + i as u32, *b);
        }
        s.crash(false); // starts anew
        s.run(4000);
        assert_eq!(s.bk(0x47), af, "{mode:x} {flat}");
        if af == 0x6140 {
            s.ptt(true);
            s.run(200);
            assert_eq!(s.bk(0x40), 0x37E2);
        }
    }
}

/// The records of the settings share the wear; the last one counts, the calibration stays whole.
#[test]
fn settings_rotate() {
    let mut s = start(afsk(), Memory::Factory);
    let calibration: Vec<u8> = (0x1E00..0x2000).map(|a| s.eeprom(a)).collect();
    let before: Vec<u8> = (0..0x1D80).map(|a| s.eeprom(a)).collect();
    for _ in 0..11 {
        s.keys(&[Key::Up]);
        s.run(3400);
    }
    let f = s.bk(0x38) | s.bk(0x39) << 16;
    assert_eq!(f, 14_480_000 + 11 * 1250);
    assert_eq!(s.stat(4), 11 * 4);
    assert!((0x1D80..0x1E00).step_by(32).all(|a| s.eeprom(a) == 0x36));
    assert!((0..0x1D80).map(|a| s.eeprom(a)).eq(before));
    assert!((0x1E00..0x2000).map(|a| s.eeprom(a)).eq(calibration));
    drop(s);
    let s = start(Radio::default(), Memory::Kept);
    assert_eq!(s.bk(0x38) | s.bk(0x39) << 16, f);
}

/// Another rate: used when the menu item is left, and kept.
#[test]
fn other_baud_rate() {
    let mut s = start(afsk(), Memory::Factory);
    menu(&mut s, BAUD, 1);
    s.host_baud(38400);
    s.run(6000);
    let f = frames(3, 60);
    s.send(&f[..1]);
    s.run(2000);
    same(&s.heard(), &f[..1]);
    drop(s);
    let mut s = Setup::image(Pr430::new(&params(), afsk()).with_seed(1), Memory::Kept, 38400);
    s.run(2000);
    s.send(&f[1..]);
    s.run(3000);
    same(&s.heard(), &f[1..]);
}

/// Paxon's normal 6PACK driver.
#[test]
fn sixpack() {
    let mut s = Setup::image(Sixpack::new(&params()).with_seed(1), Memory::Factory, 57600);
    s.run(1500);
    assert!(s.paxon.in_sync());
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.run_alone(300);
    s.stat_reset();
    let (number, rest) = tool_answer(&after_6pack(s.tool(0x0514, &[1, 2, 3, 4], 100)));
    assert_eq!((number, rest.len()), (0x0515, 36));
    assert_eq!(&rest[..16], b"UV-K5-V1 1.8\0\0\0\0");
    for (step, wait) in [(16u8, 20), (128, 60)] {
        for from in [(0u32, 0x2000u32, 0u32)] {
            for at in (from.0..from.1).step_by(step as usize) {
                let (number, rest) = tool_answer(&s.tool(0x051B, &read_message(at, step), wait));
                assert_eq!(number, 0x051C);
                assert_eq!(rest[..4], [at as u8, (at >> 8) as u8, step, 0]);
                let want: Vec<u8> = (0..step as u32).map(|i| s.eeprom(from.2 + at - from.0 + i)).collect();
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.run(5000); // the settings are saved
    let memory = |s: &Setup<Pr430>| (0..0x2000u32).map(|a| s.eeprom(a)).collect::<Vec<_>>();
    let before = memory(&s);
    s.tool(0x0514, &[1, 2, 3, 4], 100);
    let writes = s.stat(4);
    for at in [0u32, 0x1D80, 0x1DF0, 0xB000] {
        let mut m = read_message(at, 16);
        m[3] = 1;
        m.extend([0x55; 16]);
        assert!(s.tool(0x051D, &m, 200).is_empty());
    }
    assert!(s.tool(0x05DD, &[], 200).is_empty());
    for (at, n) in [(0x2000u32, 16u8), (0x1FF8, 16), (0xB000, 16), (0x1E00, 0), (0x1E00, 129)] {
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
    (0..0x1D80u32).chain(0x1E00..0x2000).map(|a| s.eeprom(a)).collect()
}

/// A calibration that got lost comes back with UV Studio, the transmitter with it; what lies beside
/// it stays.
#[test]
fn calibration_can_be_restored() {
    for at in [0x1E00u32] {
        let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
        for a in 0x1C00..0x1D80u32 {
            s.set_memory(a, a as u8 ^ 0x5A);
        }
        let good = around(&s);
        let cal: Vec<u8> = (0x1E00u32..0x1E00u32 + 0x200).map(|a| s.eeprom(a)).collect();
        for a in 0x1E00u32..0x1E00u32 + 0x200 {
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
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.run(5000); // the settings are saved
    let writes = s.stat(4);
    let cal: Vec<u8> = (0x1E00u32..0x1E00u32 + 0x200).map(|a| s.eeprom(a)).collect();
    assert_eq!(restore(&mut s, &cal, 0x1E00), 32);
    assert_eq!(s.stat(4), writes);
}

/// An empty file, one of something else, one without its start, a program that did not say hello:
/// nothing is written (the emulator would refuse it), and 6PACK goes on.
#[test]
fn no_wrong_calibration_gets_written() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.run(5000);
    let before = around(&s);
    let cal: Vec<u8> = (0x1E00u32..0x1E00u32 + 0x200).map(|a| s.eeprom(a)).collect();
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

/// Paxon runs, and one wrong bit on the line makes a calibration byte out of its resync byte or its
/// LED byte, or one falls into a frame: the transmitter stays off.
#[test]
fn no_calibration_by_a_damaged_byte() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    let damaged: [&[u8]; 5] =
        [&[0xE0], &[0xE0, 0x60], &[0xE8, 0xE0], &[0xE0, 0x60, 0x40, 0x3E], &[0x40, 0x01, 0xE0, 0x02, 0x40]];
    for d in damaged {
        s.raw(&[0xE8]);
        s.run_alone(100);
        s.raw(d);
        s.run_alone(100);
        s.raw(&[0xE8]);
        for _ in 0..25 {
            s.run_alone(20);
            assert!(!s.keyed(), "{d:02x?}");
        }
    }
    // the same with the driver itself at the port, between two of its resync bytes
    for _ in 0..10 {
        while !s.just_synced() {
            s.run(1);
        }
        s.run(40);
        s.raw(&[0xE0]);
        for _ in 0..25 {
            s.run(20);
            assert!(!s.keyed());
        }
    }
}

/// The plain 6PACK driver sends the calibration byte alone, up to a second before the next.
#[test]
fn sixpack_calibrates() {
    let mut s = Setup::image(Sixpack::new(&params()).with_seed(1), Memory::Factory, 57600);
    s.run(1800);
    s.calibrate(1);
    s.run(1500);
    assert!(s.keyed());
    s.calibrate(0);
    s.run(16_000);
    assert_eq!(s.calibrations(), (1, 1));
    assert!(!s.keyed());
}

/// A calibration byte from nowhere (a program that speaks something else, noise on the line): nobody
/// is connected, so the transmitter stays off.
#[test]
fn no_calibration_without_a_host() {
    let mut s = start(on(438_300_000, Mode::Afsk), Memory::Factory);
    s.run_alone(4000);
    s.raw(&[0xE0]);
    for _ in 0..50 {
        s.run_alone(20);
        assert!(!s.keyed());
    }
}
