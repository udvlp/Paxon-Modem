//! A transceiver on a serial port that Paxon's driver holds, in simulated time: the modules of
//! the firmware (`sim.c`) or the finished image in the emulator (`emu.c`).

use std::collections::VecDeque;
use std::sync::{Mutex, MutexGuard};
use std::time::{Duration, Instant};

use devices::tnc::{Output, Protocol};
use devices::{Detail, DeviceStatus};

unsafe extern "C" {
    fn sim_init(f: u32, m: i32);
    fn sim_allow_tx(on: i32);
    fn sim_frequency() -> u32;
    fn sim_shift() -> i32;
    fn sim_mode() -> i32;
    fn sim_power() -> i32;
    fn sim_input(b: u8) -> i32;
    fn sim_ms();
    fn sim_output(to: *mut u8, max: u32) -> u32;
}

unsafe extern "C" {
    fn emu_init(image: *const u8, len: u32, nor: i32, dtr: i32, baud: u32);
    fn emu_host_baud(baud: u32);
    fn emu_done();
    fn emu_ms(ms: u32);
    fn emu_error() -> *const std::ffi::c_char;
    fn emu_usb_ready() -> i32;
    fn emu_host(p: *const u8, n: u32);
    fn emu_host_waiting() -> u32;
    fn emu_output(to: *mut u8, max: u32) -> u32;
    fn emu_air_mode(fsk: i32, noise: f64);
    fn emu_air_send(f: *const u8, n: u32) -> i32;
    fn emu_air_heard(to: *mut u8, max: u32) -> u32;
    fn emu_key(col: i32, row: i32);
    fn emu_ptt(on: i32);
    fn emu_battery(v: f64);
    fn emu_bk(reg: u32) -> u32;
    fn emu_nor(a: u32) -> u32;
    fn emu_set_nor(a: u32, v: u32);
    fn emu_calibration_open();
    fn emu_squelch(level: i32, noise: i32);
    fn emu_keyed() -> i32;
    fn emu_speaker() -> i32;
    fn emu_flashlight() -> i32;
    fn emu_lcd(to: *mut u8);
    fn emu_stat(i: i32) -> u32;
    fn emu_stat_reset();
    fn emu_air_only(f: u32);
    fn emu_clock(off: f64, phase: u32);
    fn emu_crash(fault: i32);
    fn emu_replug(dtr: i32);
    fn emu_bus_silent(resume: i32);
}

pub const MODE_FSK: i32 = 0x80;
pub const MODE_AFSK: i32 = 0x81;
pub const MODE_FM: i32 = 0x10;

/// The firmware has one state: one test at a time.
static LOCK: Mutex<()> = Mutex::new(());

pub struct Setup<P> {
    pub paxon: P,
    pub now: Instant,
    pub ms: u64,
    wake: Instant,
    to_radio: VecDeque<u8>,
    /// Since when the radio takes nothing, ms.
    stalled: u64,
    pub longest_stall: u64,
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
    emulated: bool,
    _one: MutexGuard<'static, ()>,
}

impl<P: Protocol> Setup<P> {
    pub fn new(paxon: P, frequency: u32, mode: i32) -> Self {
        let one = LOCK.lock().unwrap_or_else(|e| e.into_inner());
        unsafe {
            emu_done();
            sim_init(frequency, mode)
        };
        Self::start(paxon, one, false)
    }

    /// The finished firmware in the emulator, Paxon at the USB.
    pub fn image(paxon: P, nor: Nor, dtr: bool) -> Self {
        Self::emulated(paxon, nor, dtr, 0)
    }

    /// The same with Paxon at the programming cable, nothing at the USB.
    pub fn cable(paxon: P, nor: Nor, baud: u32) -> Self {
        Self::emulated(paxon, nor, false, baud)
    }

    fn emulated(paxon: P, nor: Nor, dtr: bool, baud: u32) -> Self {
        let one = LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../build/firmware/uvk5v3-6pack.bin");
        let image = std::fs::read(path).expect("build.ps1 first");
        unsafe {
            emu_init(image.as_ptr(), image.len() as u32, nor as i32, dtr as i32, baud);
            if baud != 0 {
                emu_ms(600);
                check_emulator();
            }
            // Paxon opens the port when it is there
            while baud == 0 && emu_usb_ready() == 0 {
                emu_ms(10);
                check_emulator();
            }
        }
        Self::start(paxon, one, true)
    }

    fn start(mut paxon: P, one: MutexGuard<'static, ()>, emulated: bool) -> Self {
        let now = Instant::now();
        let mut out = Output::default();
        paxon.start(now, &mut out);
        let mut s = Setup {
            paxon,
            now,
            ms: 0,
            wake: now,
            to_radio: VecDeque::new(),
            stalled: 0,
            longest_stall: 0,
            writing: 0,
            longest_write: 0,
            received: Vec::new(),
            status: Vec::new(),
            debug: Vec::new(),
            from_radio: Vec::new(),
            asked: 0,
            emulated,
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
            if self.to_radio.is_empty() && !(self.emulated && unsafe { emu_host_waiting() } > 0) {
                self.writing = 0;
            } else {
                self.writing += 1;
                self.longest_write = self.longest_write.max(self.writing);
            }
            // USB: about 50 bytes per ms (the serial emulation is faster)
            if self.emulated {
                if unsafe { emu_host_waiting() } == 0 {
                    let n = self.to_radio.len().min(256);
                    let part: Vec<u8> = self.to_radio.drain(..n).collect();
                    unsafe { emu_host(part.as_ptr(), n as u32) };
                    self.stalled = 0;
                } else {
                    self.stalled += 1;
                    self.longest_stall = self.longest_stall.max(self.stalled);
                }
            }
            for _ in 0..if self.emulated { 0 } else { 50 } {
                let Some(&b) = self.to_radio.front() else { break };
                if unsafe { sim_input(b) } == 0 {
                    self.stalled += 1;
                    self.longest_stall = self.longest_stall.max(self.stalled);
                    break;
                }
                self.stalled = 0;
                self.to_radio.pop_front();
            }
            if self.emulated {
                unsafe { emu_ms(1) };
                check_emulator();
            } else {
                unsafe { sim_ms() };
            }
            let mut buf = [0u8; 4096];
            let get = if self.emulated { emu_output } else { sim_output };
            let n = unsafe { get(buf.as_mut_ptr(), buf.len() as u32) } as usize;
            if n > 0 {
                self.from_radio.extend(&buf[..n]);
                let mut out = Output::default();
                self.paxon.input(&buf[..n], self.now, &mut out);
                self.take(out);
                self.wake = self.now;
            }
        }
    }

    /// Instead of Paxon the host sends these bytes at these times (ms); what the modules of the
    /// firmware send within `ms`.
    pub fn script(&mut self, bytes: &[(u32, &[u8])], ms: u32) -> Vec<u8> {
        assert!(!self.emulated);
        let mut all = Vec::new();
        for now in 0..ms {
            for b in bytes.iter().filter(|(at, _)| *at == now).flat_map(|(_, b)| *b) {
                assert!(unsafe { sim_input(*b) } != 0);
            }
            unsafe { sim_ms() };
            let mut buf = [0u8; 4096];
            let n = unsafe { sim_output(buf.as_mut_ptr(), buf.len() as u32) } as usize;
            all.extend(&buf[..n]);
        }
        all
    }

    pub fn allow_tx(&mut self, on: bool) {
        unsafe { sim_allow_tx(on as i32) }
    }
    /// Frequency, shift, mode and power of the radio.
    pub fn radio(&self) -> (u32, i32, i32, i32) {
        unsafe { (sim_frequency(), sim_shift(), sim_mode(), sim_power()) }
    }
}

/// The SPI flash of the emulated radio.
#[derive(Clone, Copy)]
pub enum Nor {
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
    pub fn air_mode(&mut self, fsk: bool, noise: f64) {
        unsafe { emu_air_mode(fsk as i32, noise) }
    }
    /// Level (dBm) and noise at the receiver from now on: for FM, where the other station is not emulated.
    pub fn at_receiver(&mut self, level: i32, noise: i32) {
        unsafe { emu_squelch(level, noise) }
    }
    /// The other station is on this frequency (Hz) only.
    pub fn air_only(&mut self, hz: u32) {
        unsafe { emu_air_only(hz / 10) }
    }
    /// The processor is faster by this share; the phase (of 2^20) at which the tone generator starts.
    pub fn clock(&mut self, off: f64, phase: u32) {
        unsafe { emu_clock(off, phase) }
    }
    /// The firmware goes astray: `fault`: into its fault handler; else the watchdog resets it.
    pub fn crash(&mut self, fault: bool) {
        unsafe { emu_crash(fault as i32) }
    }
    /// The cable is unplugged, or the computer sleeps (`false`); it wakes up again (`true`).
    pub fn bus_silent(&mut self, resume: bool) {
        unsafe { emu_bus_silent(resume as i32) }
    }
    /// The rate of the port at the programming cable from now on.
    pub fn host_baud(&mut self, baud: u32) {
        unsafe { emu_host_baud(baud) }
    }
    /// The USB cable is unplugged and plugged in again; Paxon is there from now on.
    pub fn replug(&mut self, dtr: bool) {
        unsafe { emu_replug(dtr as i32) }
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
        unsafe { emu_set_nor(a, v.into()) }
    }
    /// From now on the firmware may write the calibration: the user wants it.
    pub fn allow_restore(&mut self) {
        unsafe { emu_calibration_open() }
    }
    /// Bytes for the radio as they are.
    pub fn raw(&mut self, p: &[u8]) {
        unsafe { emu_host(p.as_ptr(), p.len() as u32) };
    }
    /// The priority byte the radio has sent last.
    pub fn state(&self) -> u8 {
        *self.from_radio.iter().rev().find(|b| *b & 0xC0 == 0x80).unwrap()
    }
    /// The other station sends.
    pub fn air_send(&mut self, frame: &[u8]) {
        assert!(unsafe { emu_air_send(frame.as_ptr(), frame.len() as u32) } != 0);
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
    pub fn nor(&self, a: u32) -> u8 {
        unsafe { emu_nor(a) as u8 }
    }
    pub fn keyed(&self) -> bool {
        unsafe { emu_keyed() != 0 }
    }
    pub fn speaker(&self) -> bool {
        unsafe { emu_speaker() != 0 }
    }
    pub fn flashlight(&self) -> bool {
        unsafe { emu_flashlight() != 0 }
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
