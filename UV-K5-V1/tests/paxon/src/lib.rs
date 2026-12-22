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
    fn emu_eeprom(a: u32) -> u32;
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
            _one: one,
        };
        s.take(out);
        s
    }

    fn take(&mut self, out: Output) {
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
    pub fn eeprom(&self, a: u32) -> u8 {
        unsafe { emu_eeprom(a) as u8 }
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
