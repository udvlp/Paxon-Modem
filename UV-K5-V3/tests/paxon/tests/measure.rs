//! The commands for measurements (0x70 to 0x75), and FSK 9600 with them.

use devices::pr430::{Mode, Pr430, Radio};
use devices::tnc::TncParams;
use uvk5v3_paxon_test::{Key, Nor, Setup, frame};

/// Cycles of a bit, 16.16
const BIT: f64 = 5000.0 * 65536.0;

/// The processor's clock is off by `off`, the tone generators start at `phase` (of 2^20).
fn start(off: f64, phase: u32) -> Setup<Pr430> {
    let params = TncParams {
        port: "COM9".into(),
        baudrate: 57600,
        tx_delay: 25,
        persistence: 255,
        slot_time: 1,
        ..Default::default()
    };
    let want = Radio { frequency: 438_300_000, mode: Some(Mode::Fsk), ..Default::default() };
    let mut s = Setup::image(Pr430::new(&params, want).with_seed(1), Nor::Factory, true);
    s.clock(off, phase);
    // 0 MODE ... 9 FSK transmitter
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Down; 9]);
    s.keys(&[Key::Menu]);
    s.keys(&[Key::Up]);
    s.run(300);
    s.keys(&[Key::Exit, Key::Exit]);
    // measures its clock twice
    s.run(5000);
    s
}

fn frames(n: u8, len: usize) -> Vec<Vec<u8>> {
    (0..n).map(|i| frame(&vec![i.wrapping_mul(37); len + i as usize])).collect()
}

/// A command; its answer without the checksum.
fn command(s: &mut Setup<Pr430>, c: &[u8]) -> Option<Vec<u8>> {
    let mut b = [&[0xFE], c].concat();
    b.push(!b.iter().fold(0u8, |s, b| s.wrapping_add(*b)));
    let mut p = vec![0x40];
    for g in b.chunks(3) {
        let (b0, b1, b2) = (g[0], *g.get(1).unwrap_or(&0), *g.get(2).unwrap_or(&0));
        let all = [b0 & 0x3F, b0 >> 6 << 4 | b1 & 15, b1 >> 4 << 2 | b2 & 3, b2 >> 2];
        p.extend(&all[..g.len() + 1]);
    }
    p.push(0x40);
    s.from_radio.clear();
    s.raw(&p);
    s.run(60);
    let bytes: Vec<u8> = s.from_radio.iter().copied().filter(|b| b & 0x80 == 0).collect();
    bytes
        .split(|b| *b == 0x40)
        .map(|f| {
            let mut o = Vec::new();
            for g in f.chunks(4) {
                let g: &[u8] = g;
                let all = [
                    g[0] | (g.get(1).unwrap_or(&0) >> 4) << 6,
                    g.get(1).unwrap_or(&0) & 15 | (g.get(2).unwrap_or(&0) >> 2) << 4,
                    g.get(2).unwrap_or(&0) & 3 | g.get(3).unwrap_or(&0) << 2,
                ];
                o.extend(&all[..g.len() - 1]);
            }
            o
        })
        .find(|o| o.len() > 2 && o[0] == 0xFE && o[1] == c[0])
        .map(|o| o[1..o.len() - 1].to_vec())
}

fn bit(s: &mut Setup<Pr430>) -> f64 {
    let a = command(s, &[0x74]).unwrap();
    assert_eq!(a.len(), 17);
    f64::from(u32::from_be_bytes(a[1..5].try_into().unwrap()))
}

fn sends(s: &mut Setup<Pr430>) -> usize {
    s.stat_reset();
    let f = frames(7, 250);
    s.send(&f);
    s.run(4000);
    assert!(!s.keyed());
    assert_eq!(s.paxon.pending(), (0, 0));
    println!("round {} us, TIM3 {} cycles, stack {}", s.stat(0), s.stat(1), s.stat(2));
    assert!(s.stat(1) < 4700, "{} cycles", s.stat(1));
    assert!(s.stat(2) < 0xA00);
    let heard = s.heard();
    assert!(heard.iter().all(|h| f.contains(h)));
    heard.len()
}

#[test]
fn sends_fsk() {
    let mut s = start(0.0, 0);
    assert_eq!(sends(&mut s), 7);
}

/// The clock of the processor is not a crystal: it is measured against the USB.
#[test]
fn takes_any_clock() {
    for off in [0.004, -0.007, 0.009] {
        let mut s = start(off, 0);
        let ppm = (bit(&mut s) / BIT / (1.0 + off) - 1.0) * 1e6;
        println!("off by {off}: measured to {ppm:.1} ppm");
        assert!(ppm.abs() < 20.0);
        assert_eq!(sends(&mut s), 7);
    }
}

#[test]
fn sends_a_pattern() {
    let mut s = start(0.0, 0);
    let a = command(&mut s, &[0x70, 0, 0, 0, 0, 40, 8]).unwrap();
    assert_eq!(a, [0x70, 0, 0, 0, 0, 40, 8]);
    assert_eq!(sends(&mut s), 0);
    command(&mut s, &[0x70, 0, 0, 0, 0, 0, 0]).unwrap();
    assert_eq!(sends(&mut s), 7);
    assert_eq!(s.bk(0x70), 0);
}

/// The ramp of a change: without one the frames still get through here, the emulator has no noise.
#[test]
fn takes_another_ramp() {
    let mut s = start(0.0, 0);
    assert_eq!(command(&mut s, &[0x75]).unwrap(), [0x75, 3, 2, 113, 20, 50, 80]);
    assert_eq!(command(&mut s, &[0x75, 0, 0, 0]).unwrap(), [0x75, 0, 0, 0]);
    assert_eq!(sends(&mut s), 7);
    // too long for a bit
    assert_eq!(command(&mut s, &[0x75, 4, 3, 0, 10, 35, 65, 90]).unwrap(), [0x75, 0, 0, 0]);
    let ramp = [0x75, 4, 2, 113, 10, 35, 65, 90];
    assert_eq!(command(&mut s, &ramp).unwrap(), ramp);
    assert_eq!(sends(&mut s), 7);
}

#[test]
fn captures_the_audio() {
    let mut s = start(0.0, 0);
    s.air_mode(true, 300.0);
    s.air_send(&frame(&[0x55; 250]));
    s.run(100);
    assert_eq!(command(&mut s, &[0x72]).unwrap(), [0x72, 1]);
    s.run(60);
    let mut all: Vec<u8> = Vec::new();
    loop {
        let at = (all.len() as u16).to_be_bytes();
        let a = command(&mut s, &[0x73, at[0], at[1]]).unwrap();
        assert_eq!(a[..3], [0x73, at[0], at[1]]);
        if a.len() == 3 {
            break;
        }
        all.extend(&a[3..]);
    }
    assert_eq!(all.len(), 4095);
    let v: Vec<i32> = all
        .chunks(3)
        .flat_map(|p| [i32::from(p[0]) | i32::from(p[1] & 15) << 8, i32::from(p[1] >> 4) | i32::from(p[2]) << 4])
        .collect();
    let (low, high) = (*v.iter().min().unwrap(), *v.iter().max().unwrap());
    println!("audio from {low} to {high}");
    assert!((1700..2000).contains(&low) && (2100..2400).contains(&high));
}

/// Registers that decide where and how strong it sends stay with the firmware.
#[test]
fn writes_only_harmless_registers() {
    let mut s = start(0.0, 0);
    for reg in [0x00, 0x30, 0x33, 0x36, 0x38, 0x39, 0x80] {
        assert_eq!(command(&mut s, &[0x71, 0, 0x2B, 0, 0, reg, 1, 2]), None, "{reg:02x}");
    }
    assert_eq!(command(&mut s, &[0x71, 1, 0x2B, 0x05, 0x00]).unwrap(), [0x71, 1, 1]);
    s.run(100);
    assert_eq!(s.bk(0x2B), 0x0500);
    assert_eq!(command(&mut s, &[0x71, 1]).unwrap(), [0x71, 1, 0]);
    s.run(100);
    assert_eq!(s.bk(0x2B), 0x0700);
}

/// Frames right after a change from AFSK: the tone generators must not go on from its last tone. The
/// first round is the first frame after switching on.
#[test]
fn sends_fsk_after_afsk() {
    let mut s = start(0.0, 0);
    for n in 0..5u8 {
        let f = [frame(&[n; 20])];
        s.send(&f);
        let mut wait = 0;
        while s.bk(0x30) != 0xC3FA {
            s.run(1);
            wait += 1;
            assert!(wait < 1000);
        }
        // whether it gets through may be luck, this is not
        assert_eq!((s.bk(0x71), s.bk(0x72)), (0, 0), "FSK {n}");
        s.run(500);
        assert_eq!(s.heard(), f, "FSK {n}");
        assert_eq!(command(&mut s, &[0x02, 0x81]).unwrap()[..2], [0x02, 0x81]);
        let f = [frame(&vec![n * 51; 20 + n as usize])];
        s.send(&f);
        s.run(1000);
        assert_eq!(s.heard(), f, "AFSK {n}");
        assert_eq!(command(&mut s, &[0x02, 0x80]).unwrap()[..2], [0x02, 0x80]);
    }
}
