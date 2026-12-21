use rdynarmic::interface::a32::config::{UserCallbacks, UserConfig, Exception};
use rdynarmic::interface::a32::arch_version::ArchVersion;
use rdynarmic::A32Jit;
use std::time::{Duration, Instant};

struct Env { code: Vec<u32>, ticks: u64 }
impl UserCallbacks for Env {
    fn memory_read_code(&self, vaddr: u32) -> Option<u32> {
        let idx = (vaddr as usize) / 4;
        Some(*self.code.get(idx).unwrap_or(&0xEAFFFFFE))
    }
    fn memory_read_8(&self, _vaddr: u32) -> u8 { 0 }
    fn memory_read_16(&self, _vaddr: u32) -> u16 { 0 }
    fn memory_read_32(&self, _vaddr: u32) -> u32 { 0 }
    fn memory_read_64(&self, _vaddr: u32) -> u64 { 0 }
    fn memory_write_8(&mut self, _vaddr: u32, _value: u8) {}
    fn memory_write_16(&mut self, _vaddr: u32, _value: u16) {}
    fn memory_write_32(&mut self, _vaddr: u32, _value: u32) {}
    fn memory_write_64(&mut self, _vaddr: u32, _value: u64) {}
    fn call_svc(&mut self, _swi: u32) {}
    fn exception_raised(&mut self, _pc: u32, _exception: Exception) {}
    fn add_ticks(&mut self, ticks: u64) { self.ticks = self.ticks.saturating_sub(ticks); }
    fn get_ticks_remaining(&self) -> u64 { self.ticks }
}

fn run_loop(ticks: u64) -> (Duration, u32, String) {
    let env = Env { code: vec![
        0xE2500001, // subs r0, r0, #1
        0x1AFFFFFD, // bne -8 (back to subs)
        0xEAFFFFFE, // b .
    ], ticks };
    let mut config = UserConfig::new(Box::new(env));
    config.arch_version = ArchVersion::V7;
    config.always_little_endian = true;
    config.enable_cycle_counting = true;
    config.code_cache_size = 16 * 1024 * 1024;
    let t0 = Instant::now();
    let mut jit = A32Jit::new(config).expect("JIT create");
    let init = t0.elapsed();
    jit.set_register(0, u32::MAX);
    jit.set_cpsr(0x0000_01D0);
    let t1 = Instant::now();
    let hr = jit.run();
    let elapsed = t1.elapsed();
    let pc = jit.get_pc();
    (init.max(elapsed) /* dummy */, jit.get_register(0), format!("init_us={} run_us={} halt={:?} pc={:#x} r0={:#x} r1={:#x}", init.as_micros(), elapsed.as_micros(), hr, pc, jit.get_register(0), jit.get_register(1)))
}

fn main() {
    let mut out = String::new();
    out.push_str(&format!("host_arch={} rdynarmic_bench=1\n", std::env::consts::ARCH));
    // Warm up compilation/cache.
    let _ = run_loop(10_000);
    for ticks in [4_000_000u64, 40_000_000u64] {
        let (_, r0, s) = run_loop(ticks);
        out.push_str(&format!("ticks={} r0={:#x} {}\n", ticks, r0, s));
        out.push_str(&format!("mips={:.2}\n", (ticks as f64) / (s.split("run_us=").nth(1).unwrap().split_whitespace().next().unwrap().parse::<f64>().unwrap()) ));
    }
    let _ = std::fs::write("/home/mythroad/rdynarmic-bench-result.txt", &out);
    println!("{}", out);
    std::thread::sleep(Duration::from_millis(300));
}
