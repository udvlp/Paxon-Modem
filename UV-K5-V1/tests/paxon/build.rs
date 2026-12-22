fn main() {
    let modem = "../../../UV-K5-V3/src/modem";
    println!("cargo:rerun-if-changed={modem}");
    println!("cargo:rerun-if-changed=src/emu.c");
    cc::Build::new()
        .include(modem)
        // the other station: its modem is the one of the UV-K5 V3
        .files([format!("{modem}/hdlc.c"), format!("{modem}/demod.c"), "src/emu.c".into()])
        .std("c11")
        .compile("emulator");
}
