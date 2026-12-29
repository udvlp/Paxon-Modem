//! A transceiver on a serial port that Paxon's driver holds, in simulated time: the finished image
//! in the emulator (`emu.c`).

use std::collections::VecDeque;
use std::sync::{Mutex, MutexGuard};
use std::time::{Duration, Instant};

use devices::tnc::{Output, Protocol};
use devices::{Detail, DeviceStatus};

unsafe extern "C" {
    fn emu_init(image: *const u8, len: u32, memory: i32, baud: u32);
    fn emu_ms(ms: u32);
    fn emu_error() -> *const std::ffi::c_char;
    fn emu_host(p: *const u8, n: u32);
    fn emu_host_waiting() -> u32;
    fn emu_output(to: *mut u8, max: u32) -> u32;
    fn emu_host_baud(baud: u32);
    fn emu_air_noise(noise: f64, ppm: f64);
    fn emu_air_send(f: *const u8, n: u32) -> i32;
    fn emu_air_bits(bits: *const u8, n: u32) -> i32;
    fn emu_air_heard(to: *mut u8, max: u32) -> u32;
    fn emu_key(col: i32, row: i32);
    fn emu_ptt(on: i32);
    fn emu_battery(v: f64);
    fn emu_bk(reg: u32) -> u32;
    fn emu_keyed() -> i32;
    fn emu_lcd(to: *mut u8);
    fn emu_stat(i: i32) -> u32;
    fn emu_stat_reset();
    fn emu_air_only(f: u32);
    fn emu_crash(fault: i32);
    fn emu_speaker() -> i32;
    fn emu_flashlight() -> i32;
    fn emu_eeprom(a: u32) -> u32;
    fn emu_set_eeprom(a: u32, v: u32);
    fn emu_calibration_open();
    fn emu_squelch(level: i32, noise: i32);
}

/// The firmware has one state: one test at a time.
static LOCK: Mutex<()> = Mutex::new(());

pub struct Setup<P> {
    pub paxon: P,
    pub now: Instant,
    pub ms: u64,
    wake: Instant,
    to_radio: VecDeque<u8>,
    /// Since when Paxon has something to write, ms: its limit of 10 s is for all of it.
    writing: u64,
    pub longest_write: u64,
    pub received: Vec<Vec<u8>>,
    pub status: Vec<(DeviceStatus, Detail)>,
    pub debug: Vec<String>,
    /// All bytes of the radio.
    pub from_radio: Vec<u8>,
    /// Calibrations Paxon has asked for.
    asked: usize,
    _one: MutexGuard<'static, ()>,
}

impl<P: Protocol> Setup<P> {
    /// Switches the radio on and opens the port.
    pub fn image(mut paxon: P, memory: Memory, baud: u32) -> Self {
        let one = LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../build/firmware/uvk5v1-6pack.bin");
        let image = std::fs::read(path).expect("build.ps1 first");
        unsafe {
            emu_init(image.as_ptr(), image.len() as u32, memory as i32, baud);
            emu_ms(600);
        }
        check_emulator();
        let now = Instant::now();
        let mut out = Output::default();
        paxon.start(now, &mut out);
        let mut s = Setup {
            paxon,
            now,
            ms: 0,
            wake: now,
            to_radio: VecDeque::new(),
            writing: 0,
            longest_write: 0,
            received: Vec::new(),
            status: Vec::new(),
            debug: Vec::new(),
            from_radio: Vec::new(),
            asked: 0,
            _one: one,
        };
        s.take(out);
        s
    }

    fn take(&mut self, out: Output) {
        self.asked += out.write.iter().filter(|b| **b == 0xE0).count();
        self.to_radio.extend(out.write);
        self.received.extend(out.frames);
        self.status.extend(out.status);
        self.debug.extend(out.debug);
    }

    pub fn send(&mut self, frames: &[Vec<u8>]) {
        let mut out = Output::default();
        self.paxon.send(frames, self.now, &mut out);
        self.take(out);
        self.wake = self.now;
    }

    pub fn calibrate(&mut self, minutes: u32) {
        let mut out = Output::default();
        self.paxon.calibrate(minutes, self.now, &mut out);
        self.take(out);
        self.wake = self.now;
    }

    /// How many calibrations Paxon has asked for, and how many the radio has reported as done.
    pub fn calibrations(&self) -> (usize, usize) {
        (self.asked, self.from_radio.iter().filter(|b| **b & 0xF8 == 0xE0).count())
    }

    /// Runs `ms` milliseconds.
    pub fn run(&mut self, ms: u64) {
        for _ in 0..ms {
            self.now += Duration::from_millis(1);
            self.ms += 1;
            // the device thread writes and does not call the driver while the port is stuck
            if self.now >= self.wake && self.to_radio.is_empty() {
                let mut out = Output::default();
                let wait = self.paxon.service(self.now, &mut out);
                self.wake = self.now + wait.unwrap_or(Duration::from_secs(1));
                self.take(out);
            }
            if self.to_radio.is_empty() && unsafe { emu_host_waiting() } == 0 {
                self.writing = 0;
            } else {
                self.writing += 1;
                self.longest_write = self.longest_write.max(self.writing);
            }
            // nothing holds the line up: it takes what is there at its rate
            if unsafe { emu_host_waiting() } < 256 {
                let n = self.to_radio.len().min(256);
                let part: Vec<u8> = self.to_radio.drain(..n).collect();
                unsafe { emu_host(part.as_ptr(), n as u32) };
            }
            unsafe { emu_ms(1) };
            check_emulator();
            let mut buf = [0u8; 4096];
            let n = unsafe { emu_output(buf.as_mut_ptr(), buf.len() as u32) } as usize;
            if n > 0 {
                self.from_radio.extend(&buf[..n]);
                let mut out = Output::default();
                self.paxon.input(&buf[..n], self.now, &mut out);
                self.take(out);
                self.wake = self.now;
            }
        }
    }
}

/// The EEPROM of the emulated radio.
#[derive(Clone, Copy)]
pub enum Memory {
    Blank = 0,
    Factory = 1,
    /// As the test before left it: the radio was switched off and on.
    Kept = 2,
}

fn check_emulator() {
    let e = unsafe { std::ffi::CStr::from_ptr(emu_error()) }.to_string_lossy();
    assert!(e.is_empty(), "emulator: {e}");
}

/// The keys: column (0 none) and row of the matrix.
#[derive(Clone, Copy)]
#[rustfmt::skip]
pub enum Key {
    Side1 = 0, Side2 = 1,
    Menu = 4, D1 = 5, D4 = 6, D7 = 7,
    Up = 8, D2 = 9, D5 = 10, D8 = 11,
    Down = 12, D3 = 13, D6 = 14, D9 = 15,
    Exit = 16, Star = 17, D0 = 18, F = 19,
}

/// Around the emulated radio.
impl<P: Protocol> Setup<P> {
    /// Jitter of the other station's signal, in bits, and how much slower its clock is.
    pub fn air_noise(&mut self, noise: f64, ppm: f64) {
        unsafe { emu_air_noise(noise, ppm) }
    }
    /// The rate of the host's port from now on.
    pub fn host_baud(&mut self, baud: u32) {
        unsafe { emu_host_baud(baud) }
    }
    pub fn speaker(&self) -> bool {
        unsafe { emu_speaker() != 0 }
    }
    pub fn flashlight(&self) -> bool {
        unsafe { emu_flashlight() != 0 }
    }
    pub fn eeprom(&self, a: u32) -> u8 {
        unsafe { emu_eeprom(a) as u8 }
    }
    /// Level (dBm) and noise at the receiver from now on, while the other station is silent.
    pub fn at_receiver(&mut self, level: i32, noise: i32) {
        unsafe { emu_squelch(level, noise) }
    }
    /// The other station is on this frequency (Hz) only.
    pub fn air_only(&mut self, hz: u32) {
        unsafe { emu_air_only(hz / 10) }
    }
    /// The firmware goes astray: `fault`: into its fault handler; else it hangs in a loop.
    pub fn crash(&mut self, fault: bool) {
        unsafe { emu_crash(fault as i32) }
    }
    /// `ms` milliseconds without a program at the port; what the radio sends all the same.
    pub fn run_alone(&mut self, ms: u32) -> Vec<u8> {
        let mut buf = vec![0u8; 1 << 16];
        unsafe { emu_ms(ms) };
        check_emulator();
        let n = unsafe { emu_output(buf.as_mut_ptr(), buf.len() as u32) } as usize;
        buf.truncate(n);
        buf
    }
    /// A program for the calibration sends this message (number and the rest) instead of Paxon; what
    /// the radio sends within `ms`.
    pub fn tool(&mut self, number: u16, rest: &[u8], ms: u32) -> Vec<u8> {
        let p = tool_packet(number, rest);
        unsafe { emu_host(p.as_ptr(), p.len() as u32) };
        self.run_alone(ms)
    }
    pub fn set_memory(&mut self, a: u32, v: u8) {
        unsafe { emu_set_eeprom(a, v.into()) }
    }
    /// From now on the firmware may write the calibration: the user wants it.
    pub fn allow_restore(&mut self) {
        unsafe { emu_calibration_open() }
    }
    /// Bytes for the radio as they are.
    pub fn raw(&mut self, p: &[u8]) {
        unsafe { emu_host(p.as_ptr(), p.len() as u32) };
    }
    /// The answer to a resync byte is the last thing the radio has sent.
    pub fn just_synced(&self) -> bool {
        self.from_radio.last() == Some(&0xE9)
    }
    /// The priority byte the radio has sent last.
    pub fn state(&self) -> u8 {
        *self.from_radio.iter().rev().find(|b| *b & 0xC0 == 0x80).unwrap()
    }
    /// The other station sends.
    pub fn air_send(&mut self, frame: &[u8]) {
        assert!(unsafe { emu_air_send(frame.as_ptr(), frame.len() as u32) } != 0);
    }
    /// The other station sends flags, these bits (before NRZI) and flags.
    pub fn air_bits(&mut self, bits: &[u8]) {
        let flags = |n| [0, 1, 1, 1, 1, 1, 1, 0].repeat(n);
        let all = [flags(45), bits.to_vec(), flags(3)].concat();
        assert!(unsafe { emu_air_bits(all.as_ptr(), all.len() as u32) } != 0);
    }
    /// What the other station heard since the last call.
    pub fn heard(&mut self) -> Vec<Vec<u8>> {
        let mut buf = vec![0u8; 1 << 16];
        let n = unsafe { emu_air_heard(buf.as_mut_ptr(), buf.len() as u32) } as usize;
        let (mut frames, mut rest) = (Vec::new(), &buf[..n]);
        while rest.len() > 2 {
            let len = rest[0] as usize | (rest[1] as usize) << 8;
            frames.push(rest[2..2 + len].to_vec());
            rest = &rest[2 + len..];
        }
        frames
    }
    pub fn key_for(&mut self, k: Key, ms: u64) {
        let k = k as i32;
        unsafe { emu_key(k / 4, k % 4) };
        self.run(ms);
        unsafe { emu_key(-1, 0) };
        self.run(100);
    }
    /// Down until the next call.
    pub fn hold(&mut self, k: Option<Key>) {
        let k = k.map_or(-4, |k| k as i32);
        unsafe { emu_key(k / 4, (k + 4) % 4) };
    }
    pub fn keys(&mut self, keys: &[Key]) {
        for &k in keys {
            self.key_for(k, 100);
        }
    }
    pub fn ptt(&mut self, on: bool) {
        unsafe { emu_ptt(on as i32) }
    }
    pub fn battery(&mut self, volts: f64) {
        unsafe { emu_battery(volts) }
    }
    pub fn bk(&self, reg: u32) -> u32 {
        unsafe { emu_bk(reg) }
    }
    pub fn keyed(&self) -> bool {
        unsafe { emu_keyed() != 0 }
    }
    /// See `emu_stat`.
    pub fn stat(&self, i: i32) -> u32 {
        unsafe { emu_stat(i) }
    }
    pub fn stat_reset(&mut self) {
        unsafe { emu_stat_reset() }
    }
    /// The display as a PBM picture in build/screens.
    pub fn screen(&self, name: &str) -> Vec<u8> {
        let mut px = vec![0u8; 128 * 64];
        unsafe { emu_lcd(px.as_mut_ptr()) };
        let dir = concat!(env!("CARGO_MANIFEST_DIR"), "/../../build/screens");
        std::fs::create_dir_all(dir).unwrap();
        let mut s = String::from("P1\n128 64\n");
        for row in px.chunks(128) {
            s.extend(row.iter().map(|p| if *p != 0 { '1' } else { '0' }));
            s.push('\n');
        }
        std::fs::write(format!("{dir}/{name}.pbm"), s).unwrap();
        px
    }
}

/// A packet of the programs that back up the calibration, as they send it.
pub fn tool_packet(number: u16, rest: &[u8]) -> Vec<u8> {
    let mut m = [number.to_le_bytes(), (rest.len() as u16).to_le_bytes()].concat();
    m.extend(rest);
    let mut p = [&[0xAB, 0xCD][..], &(m.len() as u16).to_le_bytes()].concat();
    let mut crc = 0u16;
    for b in &m {
        crc ^= u16::from(*b) << 8;
        for _ in 0..8 {
            crc = if crc & 0x8000 != 0 { crc << 1 ^ 0x1021 } else { crc << 1 };
        }
    }
    m.extend(crc.to_le_bytes());
    p.extend(tool_mask(&m));
    p.extend([0xDC, 0xBA]);
    p
}

fn tool_mask(m: &[u8]) -> Vec<u8> {
    let table = *b"\x16\x6C\x14\xE6\x2E\x91\x0D\x40\x21\x35\xD5\x40\x13\x03\xE9\x80";
    m.iter().zip(table.iter().cycle()).map(|(b, t)| b ^ t).collect()
}

/// The answer: exactly one packet, nothing around it. Number and the rest.
pub fn tool_answer(p: &[u8]) -> (u16, Vec<u8>) {
    assert!(p.len() >= 12 && p[..2] == [0xAB, 0xCD], "{p:02X?}");
    let n = p[2] as usize | (p[3] as usize) << 8;
    assert_eq!(p.len(), n + 8);
    assert_eq!(p[n + 6..], [0xDC, 0xBA]);
    let m = tool_mask(&p[4..n + 6]);
    assert_eq!(m[n..], [0xFF, 0xFF]);
    assert_eq!(m[2] as usize | (m[3] as usize) << 8, n - 4);
    (m[0] as u16 | (m[1] as u16) << 8, m[4..n].to_vec())
}

/// An AX.25 UI frame.
pub fn frame(info: &[u8]) -> Vec<u8> {
    let mut f = Vec::new();
    for (call, ssid) in [("DK0XYZ", 0xE0u8), ("DL1ABC", 0x61)] {
        f.extend(call.bytes().map(|c| c << 1));
        f.push(ssid);
    }
    f.extend([0x03, 0xF0]);
    f.extend(info);
    f
}

/// The blocks of FX.25 other senders use: tag, bytes of data, check bytes.
const FX25: [(u64, usize, usize); 6] = [
    (0x8F05_6EB4_3696_60EE, 32, 16),
    (0xC7DC_0508_F3D9_B09E, 64, 16),
    (0xFF94_DC63_4F1C_FF4E, 128, 32),
    (0x3ADB_0C13_DEAE_2836, 191, 64),
    (0x6E26_0B1A_C583_5FAE, 223, 32),
    (0xB74D_B7DF_8A53_2F3E, 239, 16),
];

/// An AX.25 frame in the smallest block of FX.25, as bits before NRZI, and the check bytes. The zeros
/// that a short block leaves out lie `behind` the data (as Dire Wolf has it) or in front of them.
pub fn fx25(frame: &[u8], behind: bool) -> (Vec<u8>, usize) {
    let flag = [0u8, 1, 1, 1, 1, 1, 1, 0];
    let mut fcs = 0xFFFFu16;
    for b in frame {
        fcs ^= u16::from(*b);
        for _ in 0..8 {
            fcs = if fcs & 1 != 0 { fcs >> 1 ^ 0x8408 } else { fcs >> 1 };
        }
    }
    let (mut bits, mut ones) = (flag.to_vec(), 0);
    for b in frame.iter().chain(&(!fcs).to_le_bytes()) {
        for i in 0..8 {
            let bit = b >> i & 1;
            bits.push(bit);
            ones = if bit == 1 { ones + 1 } else { 0 };
            if ones == 5 {
                bits.push(0);
                ones = 0;
            }
        }
    }
    bits.extend(flag);
    let (tag, size, check) = *FX25.iter().find(|t| t.1 * 8 >= bits.len()).expect("fits");
    bits.extend(flag.iter().cycle().take(size * 8 - bits.len()));
    let mut data: Vec<u8> = bits.chunks(8).map(|c| c.iter().rev().fold(0, |b, x| b << 1 | x)).collect();

    let mul = |mut a: u8, mut b: u8| {
        let mut p = 0;
        while b != 0 {
            p ^= if b & 1 != 0 { a } else { 0 };
            a = a << 1 ^ if a & 0x80 != 0 { 0x1D } else { 0 };
            b >>= 1;
        }
        p
    };
    // the generator (x - 2)(x - 2^2)..., the highest power first, without its 1
    let (mut generator, mut root) = (vec![1u8], 1u8);
    for _ in 0..check {
        root = mul(root, 2);
        let mut next = generator.clone();
        next.push(0);
        for (n, g) in next[1..].iter_mut().zip(&generator) {
            *n ^= mul(*g, root);
        }
        generator = next;
    }
    if behind {
        data.resize(255 - check, 0);
    }
    let mut rest = vec![0u8; check];
    for d in data {
        let f = d ^ rest[0];
        rest.rotate_left(1);
        rest[check - 1] = 0;
        for (r, g) in rest.iter_mut().zip(&generator[1..]) {
            *r ^= mul(f, *g);
        }
    }
    let mut all: Vec<u8> = (0..64).map(|i| (tag >> i & 1) as u8).collect();
    all.extend(bits);
    all.extend(rest.iter().flat_map(|b| (0..8).map(move |i| b >> i & 1)));
    (all, check)
}
