fn main() {
    let modem = "../../src/modem";
    println!("cargo:rerun-if-changed={modem}");
    println!("cargo:rerun-if-changed=src/sim.c");
    println!("cargo:rerun-if-changed=src/emu.c");
    cc::Build::new()
        .include(modem)
        .files([
            format!("{modem}/hdlc.c"),
            format!("{modem}/demod.c"),
            format!("{modem}/tnc.c"),
            "src/sim.c".into(),
            "src/emu.c".into(),
        ])
        .std("c11")
        .compile("firmware");
}
