//! C ABI bridge between EasyMrp's C runtime and the pure-Rust rdynarmic A32 JIT.
//!
//! The interface mirrors the Dynarmic C++ wrapper that was removed after the
//! libLLVM experiment.  Callback lifecycle pointers supplied by rdynarmic are
//! used to interrupt compiled code; no Rust references alias a live Jit.

#![allow(non_camel_case_types)]
#![allow(non_snake_case)]

mod graphics;

use std::ffi::c_char;
use std::mem::size_of;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

use rdynarmic::interface::a32::arch_version::ArchVersion;
use rdynarmic::interface::a32::config::{empty_coprocessors, Exception, UserCallbacks, UserConfig};
use rdynarmic::interface::halt_reason::HaltReason;
use rdynarmic::interface::optimization_flags::OptimizationFlag;
use rdynarmic::A32Jit;

const PAGE_SIZE: usize = 4096;
const PAGE_BITS: u32 = 12;
const PAGE_COUNT: usize = 1 << (32 - PAGE_BITS);
const RETURN_SENTINEL: u32 = 0x1000;
const RETURN_SVC: u32 = 0xEF0000FF;
const UNLIMITED_TICK_SLICE: u64 = 1_000_000;

const ARM_BACKEND_DYNARMIC: i32 = 1;
const ARM_STOP_RETURN: i32 = 0;
const ARM_STOP_INVALID_MEMORY: i32 = 1;
const ARM_STOP_INVALID_INSTRUCTION: i32 = 2;
const ARM_STOP_TIMEOUT: i32 = 3;
const ARM_STOP_ERROR: i32 = 4;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct GuestMemoryRegion {
    base: u32,
    size: u32,
    host: *mut u8,
    permissions: u32,
    fixed_mapping: bool,
}

#[repr(C)]
pub struct GuestMemory {
    low: GuestMemoryRegion,
    main: GuestMemoryRegion,
}

#[repr(C)]
pub struct ArmRuntime {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ArmRunOptions {
    start: u32,
    stop: u32,
    thumb: bool,
    timeout_us: u64,
    instruction_limit: u64,
}

#[repr(C)]
pub struct ArmRunResult {
    reason: i32,
    pc: u32,
    fault_address: u32,
    backend_error: i32,
    message: *const c_char,
}

type CodeHook = unsafe extern "C" fn(*mut ArmRuntime, u32, u32, *mut std::ffi::c_void) -> bool;

#[repr(C)]
struct ArmRuntimeOps {
    destroy: Option<unsafe extern "C" fn(*mut ArmRuntime)>,
    reg_read: Option<unsafe extern "C" fn(*mut ArmRuntime, i32, *mut u32) -> bool>,
    reg_write: Option<unsafe extern "C" fn(*mut ArmRuntime, i32, u32) -> bool>,
    mem_read: Option<unsafe extern "C" fn(*mut ArmRuntime, u32, *mut std::ffi::c_void, usize) -> bool>,
    mem_write: Option<unsafe extern "C" fn(*mut ArmRuntime, u32, *const std::ffi::c_void, usize) -> bool>,
    run: Option<unsafe extern "C" fn(*mut ArmRuntime, *const ArmRunOptions) -> ArmRunResult>,
    add_code_hook:
        Option<unsafe extern "C" fn(*mut ArmRuntime, u32, u32, CodeHook, *mut std::ffi::c_void) -> bool>,
}

extern "C" {
    fn arm_runtime_alloc(
        ops: *const ArmRuntimeOps,
        kind: i32,
        memory: *mut GuestMemory,
        backend: *mut std::ffi::c_void,
    ) -> *mut ArmRuntime;
    fn arm_runtime_backend_data(runtime: *mut ArmRuntime) -> *mut std::ffi::c_void;
    fn guest_memory_read(memory: *const GuestMemory, address: u32, data: *mut std::ffi::c_void, size: usize) -> bool;
    fn guest_memory_write(memory: *mut GuestMemory, address: u32, data: *const std::ffi::c_void, size: usize) -> bool;
}

#[derive(Clone, Copy)]
struct CodeHookEntry {
    begin: u32,
    end: u32,
    callback: CodeHook,
    user_data: usize,
}

struct Shared {
    hooks: Mutex<Vec<CodeHookEntry>>,
    /* Coarse page bitmap: a code fetch outside hook pages skips the mutex and
     * the linear hook scan.  MRP translation fetches thousands of words and
     * the bridge table has hundreds of hooks, so this is a large startup and
     * internal-app-switch saving. */
    hook_pages: Vec<AtomicU64>,
    executable: Vec<AtomicBool>,
    pending_invalidations: Mutex<Vec<(u32, usize)>>,
    pending_address: AtomicU32,
    fault_address: AtomicU32,
    stop_reason: AtomicI32,
    pending_bridge: AtomicBool,
    memory_fault: AtomicBool,
    ticks_remaining: AtomicU64,
    runtime: AtomicUsize,
    page_table_ptr: AtomicUsize,
    halt_reason_ptr: AtomicUsize,
    state_ptr: AtomicUsize,
    running: AtomicBool,
}

impl Shared {
    fn new(page_table_ptr: usize) -> Self {
        let mut executable = Vec::with_capacity(PAGE_COUNT);
        executable.resize_with(PAGE_COUNT, || AtomicBool::new(false));
        Self {
            hooks: Mutex::new(Vec::new()),
            hook_pages: (0..((PAGE_COUNT + 63) / 64))
                .map(|_| AtomicU64::new(0))
                .collect(),
            executable,
            pending_invalidations: Mutex::new(Vec::new()),
            pending_address: AtomicU32::new(0),
            fault_address: AtomicU32::new(0),
            stop_reason: AtomicI32::new(ARM_STOP_ERROR),
            pending_bridge: AtomicBool::new(false),
            memory_fault: AtomicBool::new(false),
            ticks_remaining: AtomicU64::new(0),
            runtime: AtomicUsize::new(0),
            page_table_ptr: AtomicUsize::new(page_table_ptr),
            halt_reason_ptr: AtomicUsize::new(0),
            state_ptr: AtomicUsize::new(0),
            running: AtomicBool::new(false),
        }
    }

    fn find_hook(&self, address: u32) -> Option<CodeHookEntry> {
        let page = (address >> PAGE_BITS) as usize;
        if page >= PAGE_COUNT {
            return None;
        }
        let page_word = self.hook_pages[page >> 6].load(Ordering::Relaxed);
        if page_word & (1u64 << (page & 63)) == 0 {
            return None;
        }
        match self.hooks.lock() {
            Ok(hooks) => hooks
                .iter()
                .find(|h| address >= h.begin && address <= h.end)
                .copied(),
            Err(_) => None,
        }
    }

    fn is_executable(&self, address: u32) -> bool {
        let page = (address >> PAGE_BITS) as usize;
        page < self.executable.len() && self.executable[page].load(Ordering::Relaxed)
    }
}

struct Callbacks {
    memory: *mut GuestMemory,
    shared: Arc<Shared>,
    halt_reason: AtomicUsize,
}

// GuestMemory is only accessed through the C memory helpers and the JIT is
// driven from its owning main thread; the raw pointer is stable for its
// lifetime.
unsafe impl Send for Callbacks {}

impl Callbacks {
    fn new(memory: *mut GuestMemory, shared: Arc<Shared>) -> Self {
        Self {
            memory,
            shared,
            halt_reason: AtomicUsize::new(0),
        }
    }

    fn halt(&self) {
        let ptr = self.halt_reason.load(Ordering::Relaxed) as *const AtomicU32;
        if !ptr.is_null() {
            unsafe {
                (*ptr).fetch_or(HaltReason::USER_DEFINED1.bits(), Ordering::SeqCst);
            }
        }
    }

    fn fail_memory(&self, address: u32) {
        self.shared.fault_address.store(address, Ordering::Relaxed);
        self.shared.memory_fault.store(true, Ordering::Relaxed);
        self.shared.stop_reason.store(ARM_STOP_INVALID_MEMORY, Ordering::Relaxed);
        self.halt();
    }

    fn read_guest<T: Default>(&self, address: u32) -> T {
        let mut value = T::default();
        let ok = unsafe {
            guest_memory_read(
                self.memory,
                address,
                &mut value as *mut T as *mut std::ffi::c_void,
                size_of::<T>(),
            )
        };
        if !ok {
            self.fail_memory(address);
        }
        value
    }

    fn write_guest<T>(&self, address: u32, value: T) {
        let ok = unsafe {
            guest_memory_write(
                self.memory,
                address,
                &value as *const T as *const std::ffi::c_void,
                size_of::<T>(),
            )
        };
        if !ok {
            self.fail_memory(address);
            return;
        }
        self.invalidate_if_executable(address, size_of::<T>());
    }

    fn invalidate_if_executable(&self, address: u32, size: usize) {
        if size == 0 {
            return;
        }
        let first = (address >> PAGE_BITS) as usize;
        let last = (((address as u64 + size as u64 - 1) >> PAGE_BITS) & 0xFFFFF) as usize;
        let mut touches_executable = false;
        if first < PAGE_COUNT && last < PAGE_COUNT {
            for page in first..=last {
                if self.shared.executable[page].load(Ordering::Relaxed) {
                    touches_executable = true;
                    break;
                }
            }
        }
        if touches_executable {
            if let Ok(mut pending) = self.shared.pending_invalidations.lock() {
                pending.push((address, size));
            }
            self.halt();
        }
    }

    fn exception_no_execute(&self, pc: u32) -> bool {
        self.shared.stop_reason.store(ARM_STOP_RETURN, Ordering::Relaxed);
        if pc == RETURN_SENTINEL {
            return true;
        }
        if self.shared.find_hook(pc).is_some() {
            self.shared.pending_bridge.store(true, Ordering::Relaxed);
            self.shared.pending_address.store(pc, Ordering::Relaxed);
            return true;
        }
        false
    }
}

impl UserCallbacks for Callbacks {
    fn memory_read_code(&self, vaddr: u32) -> Option<u32> {
        if self.shared.find_hook(vaddr).is_some() {
            // Keep the bridge table's self-referential function pointer in
            // guest data unchanged, but translate the instruction fetched at
            // that address into an SVC carrying the address.  The guest loads
            // the pointer and BLXes to it; execution then reaches call_svc().
            return Some(0xEF00_0000u32 | (vaddr & 0x00FF_FFFF));
        }
        let mut value: u32 = 0;
        let ok = unsafe {
            guest_memory_read(
                self.memory,
                vaddr,
                &mut value as *mut u32 as *mut std::ffi::c_void,
                size_of::<u32>(),
            )
        };
        if !ok {
            return None;
        }
        let page = (vaddr >> PAGE_BITS) as usize;
        if page < PAGE_COUNT {
            self.shared.executable[page].store(true, Ordering::Relaxed);
            let table = self.shared.page_table_ptr.load(Ordering::Relaxed) as *mut [*mut u8; PAGE_COUNT];
            if !table.is_null() {
                unsafe {
                    (*table)[page] = ptr::null_mut();
                }
            }
        }
        Some(value)
    }

    fn memory_read_8(&self, vaddr: u32) -> u8 { self.read_guest(vaddr) }
    fn memory_read_16(&self, vaddr: u32) -> u16 { self.read_guest(vaddr) }
    fn memory_read_32(&self, vaddr: u32) -> u32 { self.read_guest(vaddr) }
    fn memory_read_64(&self, vaddr: u32) -> u64 { self.read_guest(vaddr) }

    fn memory_write_8(&mut self, vaddr: u32, value: u8) { self.write_guest(vaddr, value); }
    fn memory_write_16(&mut self, vaddr: u32, value: u16) { self.write_guest(vaddr, value); }
    fn memory_write_32(&mut self, vaddr: u32, value: u32) { self.write_guest(vaddr, value); }
    fn memory_write_64(&mut self, vaddr: u32, value: u64) { self.write_guest(vaddr, value); }

    fn memory_write_exclusive_8(&mut self, vaddr: u32, value: u8, expected: u8) -> bool {
        if self.read_guest::<u8>(vaddr) != expected { return false; }
        self.write_guest(vaddr, value);
        true
    }
    fn memory_write_exclusive_16(&mut self, vaddr: u32, value: u16, expected: u16) -> bool {
        if self.read_guest::<u16>(vaddr) != expected { return false; }
        self.write_guest(vaddr, value);
        true
    }
    fn memory_write_exclusive_32(&mut self, vaddr: u32, value: u32, expected: u32) -> bool {
        if self.read_guest::<u32>(vaddr) != expected { return false; }
        self.write_guest(vaddr, value);
        true
    }
    fn memory_write_exclusive_64(&mut self, vaddr: u32, value: u64, expected: u64) -> bool {
        if self.read_guest::<u64>(vaddr) != expected { return false; }
        self.write_guest(vaddr, value);
        true
    }

    fn call_svc(&mut self, swi: u32) {
        let hook_address = swi & 0x00FF_FFFF;
        if let Some(hook) = self.shared.find_hook(hook_address) {
            /* Dispatch the bridge synchronously while the JIT is still active.
             * The bridge updates guest registers (including PC=LR) through the
             * runtime ops and returns.  Clear rdynarmic's SVC halt bit so the
             * dispatcher leaves the hook block through the new PC instead of
             * returning to the host and re-entering the JIT at a modified PC. */
            let rt = self.shared.runtime.load(Ordering::Relaxed) as *mut ArmRuntime;
            let cb: CodeHook = hook.callback;
            let ok = unsafe { cb(rt, hook_address, 0, hook.user_data as *mut std::ffi::c_void) };
            if !ok {
                self.shared.stop_reason.store(ARM_STOP_ERROR, Ordering::Relaxed);
                self.halt();
                return;
            }
            if self.shared.memory_fault.load(Ordering::Relaxed) {
                self.halt();
                return;
            }
            let ptr = self.halt_reason.load(Ordering::Relaxed) as *const AtomicU32;
            if !ptr.is_null() {
                unsafe {
                    (*ptr).fetch_and(!HaltReason::SVC.bits(), Ordering::SeqCst);
                }
            }
            return;
        }
        if !self.shared.memory_fault.load(Ordering::Relaxed) {
            let reason = if swi == 0xFF { ARM_STOP_RETURN } else { ARM_STOP_INVALID_INSTRUCTION };
            self.shared.stop_reason.store(reason, Ordering::Relaxed);
        }
        self.halt();
    }

    fn exception_raised(&mut self, pc: u32, exception: Exception) {
        self.shared.pending_address.store(pc, Ordering::Relaxed);
        let reason = if exception == Exception::NoExecuteFault {
            if !self.exception_no_execute(pc) {
                self.shared.fault_address.store(pc, Ordering::Relaxed);
                ARM_STOP_INVALID_MEMORY
            } else {
                ARM_STOP_RETURN
            }
        } else {
            ARM_STOP_INVALID_INSTRUCTION
        };
        self.shared.stop_reason.store(reason, Ordering::Relaxed);
        self.halt();
    }

    fn add_ticks(&mut self, ticks: u64) {
        let _ = self.shared.ticks_remaining.fetch_update(
            Ordering::Relaxed, Ordering::Relaxed,
            |left| Some(left.saturating_sub(ticks)),
        );
    }

    fn get_ticks_remaining(&self) -> u64 {
        self.shared.ticks_remaining.load(Ordering::Relaxed)
    }

    fn set_halt_reason_ptr(&mut self, ptr: *const u32) {
        self.halt_reason.store(ptr as usize, Ordering::Relaxed);
        self.shared.halt_reason_ptr.store(ptr as usize, Ordering::Relaxed);
    }
}

#[repr(C, align(16))]
struct StateExtRegsMirror([u32; 64]);

#[repr(C)]
struct StateMirror {
    cpsr_nzcv: u32,
    cpsr_q: u32,
    cpsr_jaifm: u32,
    cpsr_ge: u32,
    fpsr: u32,
    fpsr_nzcv: u32,
    regs: [u32; 16],
    upper_location_descriptor: u32,
    ext_regs: StateExtRegsMirror,
    exclusive_state: u32,
}

#[derive(Clone, Copy)]
struct RawState(usize);

impl RawState {
    fn u32_at(&self, offset: usize) -> u32 {
        unsafe { *(self.0 as *const u8).add(offset).cast::<u32>() }
    }
    fn set_u32_at(&self, offset: usize, value: u32) {
        unsafe { *(self.0 as *mut u8).add(offset).cast::<u32>() = value; }
    }
    fn reg(&self, index: usize) -> u32 {
        self.u32_at(std::mem::offset_of!(StateMirror, regs) + index * 4)
    }
    fn set_reg(&self, index: usize, value: u32) {
        self.set_u32_at(std::mem::offset_of!(StateMirror, regs) + index * 4, value);
    }
    fn cpsr(&self) -> u32 {
        let mut cpsr = self.u32_at(std::mem::offset_of!(StateMirror, cpsr_nzcv));
        cpsr |= self.u32_at(std::mem::offset_of!(StateMirror, cpsr_q));
        let ge = self.u32_at(std::mem::offset_of!(StateMirror, cpsr_ge));
        cpsr |= if (ge & (1 << 31)) != 0 { 1 << 19 } else { 0 };
        cpsr |= if (ge & (1 << 23)) != 0 { 1 << 18 } else { 0 };
        cpsr |= if (ge & (1 << 15)) != 0 { 1 << 17 } else { 0 };
        cpsr |= if (ge & (1 << 7)) != 0 { 1 << 16 } else { 0 };
        let upper = self.u32_at(std::mem::offset_of!(StateMirror, upper_location_descriptor));
        cpsr |= if (upper & 2) != 0 { 1 << 9 } else { 0 };
        cpsr |= if (upper & 1) != 0 { 1 << 5 } else { 0 };
        cpsr |= upper & 0b11111100_00000000;
        cpsr |= (upper & 0b00000011_00000000) << 17;
        cpsr |= self.u32_at(std::mem::offset_of!(StateMirror, cpsr_jaifm));
        cpsr
    }
    fn set_cpsr(&self, cpsr: u32) {
        self.set_u32_at(std::mem::offset_of!(StateMirror, cpsr_nzcv), cpsr & 0xF000_0000);
        self.set_u32_at(std::mem::offset_of!(StateMirror, cpsr_q), cpsr & (1 << 27));
        let mut ge = 0u32;
        if (cpsr & (1 << 19)) != 0 { ge |= 0xFF00_0000; }
        if (cpsr & (1 << 18)) != 0 { ge |= 0x00FF_0000; }
        if (cpsr & (1 << 17)) != 0 { ge |= 0x0000_FF00; }
        if (cpsr & (1 << 16)) != 0 { ge |= 0x0000_00FF; }
        self.set_u32_at(std::mem::offset_of!(StateMirror, cpsr_ge), ge);
        let upper_offset = std::mem::offset_of!(StateMirror, upper_location_descriptor);
        let mut upper = self.u32_at(upper_offset) & 0xFFFF_0000;
        if (cpsr & (1 << 9)) != 0 { upper |= 2; }
        if (cpsr & (1 << 5)) != 0 { upper |= 1; }
        upper |= cpsr & 0b11111100_00000000;
        upper |= (cpsr >> 17) & 0b00000011_00000000;
        self.set_u32_at(upper_offset, upper);
        self.set_u32_at(std::mem::offset_of!(StateMirror, cpsr_jaifm), cpsr & 0x0100_01DF);
    }
    fn fpscr(&self) -> u32 {
        let upper = self.u32_at(std::mem::offset_of!(StateMirror, upper_location_descriptor));
        (upper & 0xFFFF_0000)
            | self.u32_at(std::mem::offset_of!(StateMirror, fpsr))
            | self.u32_at(std::mem::offset_of!(StateMirror, fpsr_nzcv))
    }
    fn set_fpscr(&self, fpscr: u32) {
        self.set_u32_at(std::mem::offset_of!(StateMirror, fpsr_nzcv), fpscr & 0xF000_0000);
        self.set_u32_at(std::mem::offset_of!(StateMirror, fpsr), fpscr & 0x0800_009f);
        let upper_offset = std::mem::offset_of!(StateMirror, upper_location_descriptor);
        let upper = self.u32_at(upper_offset) & 0x0000_FFFF;
        self.set_u32_at(upper_offset, upper | (fpscr & 0x07F7_0000));
    }
}

struct Backend {
    memory: *mut GuestMemory,
    shared: Arc<Shared>,
    _page_table: Vec<*mut u8>,
    jit: A32Jit,
}

unsafe impl Send for Backend {}

impl Backend {
    fn new(memory: *mut GuestMemory) -> Option<Self> {
        if memory.is_null() {
            return None;
        }
        let mem = unsafe { &*memory };
        let mut page_table = vec![ptr::null_mut(); PAGE_COUNT];
        for region in [mem.low, mem.main] {
            if region.host.is_null() || region.size == 0 {
                return None;
            }
            let first = (region.base / PAGE_SIZE as u32) as usize;
            let pages = (region.size / PAGE_SIZE as u32) as usize;
            if first + pages > PAGE_COUNT {
                return None;
            }
            for page in 0..pages {
                page_table[first + page] = unsafe { region.host.add(page * PAGE_SIZE) };
            }
        }
        let shared = Arc::new(Shared::new(page_table.as_mut_ptr() as usize));
        let callbacks = Callbacks::new(memory, shared.clone());
        let mut config = UserConfig::new(Box::new(callbacks));
        config.arch_version = ArchVersion::V7;
        config.always_little_endian = true;
        config.enable_cycle_counting = true;
        config.code_cache_size = 64 * 1024 * 1024;
        config.page_table = Some(page_table.as_mut_ptr() as *mut [*mut u8; PAGE_COUNT]);
        config.absolute_offset_page_table = false;
        config.detect_misaligned_access_via_page_table = 8 | 16 | 32 | 64;
        config.optimizations = OptimizationFlag::ALL_SAFE_OPTIMIZATIONS;
        config.coprocessors = empty_coprocessors();
        let mut jit = A32Jit::new(config).ok()?;
        jit.set_cpsr(0x4000_01D3);
        shared.state_ptr.store(jit.jit_state_ptr() as usize, Ordering::Relaxed);
        Some(Self { memory, shared, _page_table: page_table, jit })
    }
}

unsafe fn backend<'a>(runtime: *mut ArmRuntime) -> &'a mut Backend {
    &mut *(arm_runtime_backend_data(runtime) as *mut Backend)
}

unsafe extern "C" fn op_destroy(runtime: *mut ArmRuntime) {
    if runtime.is_null() {
        return;
    }
    let ptr = arm_runtime_backend_data(runtime) as *mut Backend;
    if !ptr.is_null() {
        drop(Box::from_raw(ptr));
    }
}

unsafe extern "C" fn op_reg_read(runtime: *mut ArmRuntime, reg: i32, value: *mut u32) -> bool {
    if runtime.is_null() || value.is_null() {
        return false;
    }
    let bptr = arm_runtime_backend_data(runtime) as *const Backend;
    if bptr.is_null() { return false; }
    let shared_ptr = std::ptr::addr_of!((*bptr).shared);
    let shared_ref = &*shared_ptr;
    let state = RawState(shared_ref.state_ptr.load(Ordering::Relaxed));
    if state.0 == 0 { return false; }
    if (0..=15).contains(&reg) {
        *value = state.reg(reg as usize);
        true
    } else if reg == 16 {
        *value = state.cpsr();
        true
    } else if reg == 17 {
        *value = state.fpscr();
        true
    } else {
        false
    }
}

unsafe extern "C" fn op_reg_write(runtime: *mut ArmRuntime, reg: i32, value: u32) -> bool {
    if runtime.is_null() {
        return false;
    }
    let bptr = arm_runtime_backend_data(runtime) as *const Backend;
    if bptr.is_null() { return false; }
    let shared_ptr = std::ptr::addr_of!((*bptr).shared);
    let shared_ref = &*shared_ptr;
    let state = RawState(shared_ref.state_ptr.load(Ordering::Relaxed));
    if state.0 == 0 { return false; }
    if (0..=15).contains(&reg) {
        state.set_reg(reg as usize, value);
        true
    } else if reg == 16 {
        state.set_cpsr(value);
        true
    } else if reg == 17 {
        state.set_fpscr(value);
        true
    } else {
        false
    }
}

unsafe extern "C" fn op_mem_read(
    runtime: *mut ArmRuntime,
    address: u32,
    data: *mut std::ffi::c_void,
    size: usize,
) -> bool {
    if runtime.is_null() {
        return false;
    }
    let bptr = arm_runtime_backend_data(runtime) as *const Backend;
    if bptr.is_null() {
        return false;
    }
    guest_memory_read((*bptr).memory, address, data, size)
}

unsafe extern "C" fn op_mem_write(
    runtime: *mut ArmRuntime,
    address: u32,
    data: *const std::ffi::c_void,
    size: usize,
) -> bool {
    if runtime.is_null() {
        return false;
    }
    if size == 0 {
        return true;
    }
    let bptr = arm_runtime_backend_data(runtime) as *const Backend;
    if bptr.is_null() {
        return false;
    }
    let memory = (*bptr).memory;
    if !guest_memory_write(memory, address, data, size) {
        return false;
    }
    let shared_ptr = std::ptr::addr_of!((*bptr).shared);
    let shared_ref = &*shared_ptr;
    let shared = std::sync::Arc::clone(shared_ref);
    let first = (address >> PAGE_BITS) as usize;
    let last = ((address as u64 + size as u64 - 1) >> PAGE_BITS) as usize;
    if first < PAGE_COUNT && last < PAGE_COUNT {
        for page in first..=last {
            if shared.executable[page].load(Ordering::Relaxed) {
                if shared.running.load(Ordering::Relaxed) {
                    if let Ok(mut pending) = shared.pending_invalidations.lock() {
                        pending.push((address, size));
                    }
                    let halt_ptr = shared.halt_reason_ptr.load(Ordering::Relaxed) as *const AtomicU32;
                    if !halt_ptr.is_null() {
                        (*halt_ptr).fetch_or(HaltReason::USER_DEFINED1.bits(), Ordering::SeqCst);
                    }
                } else {
                    let b = &mut *(bptr as *mut Backend);
                    b.jit.invalidate_cache_range(address, size);
                }
                break;
            }
        }
    }
    true
}

unsafe extern "C" fn op_run(runtime: *mut ArmRuntime, options: *const ArmRunOptions) -> ArmRunResult {
    if runtime.is_null() || options.is_null() {
        return ArmRunResult {
            reason: ARM_STOP_ERROR,
            pc: 0,
            fault_address: 0,
            backend_error: 0,
            message: b"invalid runtime or run options\0".as_ptr() as *const c_char,
        };
    }
    let options = &*options;
    let b = backend(runtime);
    let mut callee_saved = [0u32; 9];
    for i in 0..8 {
        callee_saved[i] = b.jit.regs()[4 + i];
    }
    callee_saved[8] = b.jit.regs()[13];

    b.shared.pending_bridge.store(false, Ordering::Relaxed);
    b.shared.memory_fault.store(false, Ordering::Relaxed);
    b.shared.fault_address.store(0, Ordering::Relaxed);
    b.shared.stop_reason.store(ARM_STOP_ERROR, Ordering::Relaxed);
    b.shared.pending_address.store(0, Ordering::Relaxed);
    b.shared.ticks_remaining.store(
        if options.instruction_limit != 0 { options.instruction_limit } else { UNLIMITED_TICK_SLICE },
        Ordering::Relaxed,
    );
    b.jit.set_register(15, options.start & !1);
    b.jit.set_register(14, RETURN_SENTINEL);
    let mut cpsr = b.jit.get_cpsr();
    cpsr = if options.thumb { cpsr | (1 << 5) } else { cpsr & !(1 << 5) };
    b.jit.set_cpsr(cpsr);

    let mut last_halt = HaltReason::empty();
    let result = loop {
        // Apply deferred invalidation requests before resuming the JIT.
        let pending = match b.shared.pending_invalidations.lock() {
            Ok(mut guard) => std::mem::take(&mut *guard),
            Err(_) => Vec::new(),
        };
        for (start, len) in pending {
            b.jit.invalidate_cache_range(start, len);
        }
        // rdynarmic sets its own SVC halt bit in addition to the USER_DEFINED1
        // bit raised by our callbacks.  Stale bits from the previous run must
        // not make the next run return immediately.  Keep CACHE_INVALIDATION
        // because Jit::run processes and clears it on entry.
        let stale = b.jit.read_halt_reason() & !HaltReason::CACHE_INVALIDATION.bits();
        if stale != 0 {
            b.jit.clear_halt(HaltReason::from_bits_truncate(stale));
        }
        b.shared.running.store(true, Ordering::Relaxed);
        let run_result = catch_unwind(AssertUnwindSafe(|| b.jit.run()));
        b.shared.running.store(false, Ordering::Relaxed);
        match run_result {
            Ok(hr) => {
                last_halt = hr;
            }
            Err(_) => {
                b.shared.stop_reason.store(ARM_STOP_ERROR, Ordering::Relaxed);
                break;
            }
        }

        if b.shared.pending_bridge.load(Ordering::Relaxed) {
            b.shared.pending_bridge.store(false, Ordering::Relaxed);
            let addr = b.shared.pending_address.load(Ordering::Relaxed);
            let hook = b.shared.find_hook(addr);
            let ok = match hook {
                Some(h) => {
                    let cb: CodeHook = h.callback;
                    let rt = b.shared.runtime.load(Ordering::Relaxed) as *mut ArmRuntime;
                    cb(rt, addr, 0, h.user_data as *mut std::ffi::c_void)
                }
                None => false,
            };
            if !ok {
                b.shared.stop_reason.store(ARM_STOP_ERROR, Ordering::Relaxed);
                break;
            }
            if b.shared.memory_fault.load(Ordering::Relaxed) {
                break;
            }
            b.shared.stop_reason.store(ARM_STOP_ERROR, Ordering::Relaxed);
            continue;
        }

        let reason = b.shared.stop_reason.load(Ordering::Relaxed);
        if reason != ARM_STOP_ERROR {
            break;
        }
        // A guest/host write into a page that has already been translated
        // raises USER_DEFINED1 after queueing a cache invalidation.  That is
        // a resumable condition: the next loop iteration invalidates the
        // queued range(s) and re-enters the JIT.  Many MRPs (not dsm_gm's
        // initial path) load or patch executable data this way; without this
        // check they were reported as "execution halted unexpectedly".
        let has_pending_invalidations = b.shared.pending_invalidations.lock()
            .map(|pending| !pending.is_empty())
            .unwrap_or(false);
        if has_pending_invalidations {
            continue;
        }
        if last_halt.contains(HaltReason::CACHE_INVALIDATION) || last_halt.contains(HaltReason::STEP) {
            continue;
        }
        if !last_halt.is_empty() {
            break;
        }
        if b.shared.ticks_remaining.load(Ordering::Relaxed) == 0 {
            if options.instruction_limit == 0 {
                b.shared.ticks_remaining.store(UNLIMITED_TICK_SLICE, Ordering::Relaxed);
                continue;
            }
            b.shared.stop_reason.store(ARM_STOP_TIMEOUT, Ordering::Relaxed);
            break;
        }
        break;
    };

    let final_reason = b.shared.stop_reason.load(Ordering::Relaxed);
    if final_reason == ARM_STOP_RETURN {
        for i in 0..8 {
            b.jit.regs_mut()[4 + i] = callee_saved[i];
        }
        b.jit.regs_mut()[13] = callee_saved[8];
    }
    let message = if final_reason == ARM_STOP_ERROR {
        b"Dynarmic execution halted unexpectedly\0".as_ptr() as *const c_char
    } else {
        ptr::null()
    };
    ArmRunResult {
        reason: final_reason,
        pc: b.jit.get_pc(),
        fault_address: b.shared.fault_address.load(Ordering::Relaxed),
        backend_error: last_halt.bits() as i32,
        message,
    }
}

unsafe extern "C" fn op_add_code_hook(
    runtime: *mut ArmRuntime,
    begin: u32,
    end: u32,
    callback: CodeHook,
    user_data: *mut std::ffi::c_void,
) -> bool {
    if runtime.is_null() {
        return false;
    }
    let b = backend(runtime);
    match b.shared.hooks.lock() {
        Ok(mut hooks) => hooks.push(CodeHookEntry {
            begin,
            end,
            callback,
            user_data: user_data as usize,
        }),
        Err(_) => return false,
    }
    let first_page = (begin >> PAGE_BITS) as usize;
    let mut last_page = (end >> PAGE_BITS) as usize;
    if last_page < first_page {
        last_page = first_page;
    }
    if last_page >= PAGE_COUNT {
        last_page = PAGE_COUNT - 1;
    }
    if first_page < PAGE_COUNT {
        for page in first_page..=last_page {
            b.shared.hook_pages[page >> 6].fetch_or(1u64 << (page & 63), Ordering::Relaxed);
        }
    }
    b.jit.invalidate_cache_range(begin, (end - begin + 1) as usize);
    true
}

static OPS: ArmRuntimeOps = ArmRuntimeOps {
    destroy: Some(op_destroy),
    reg_read: Some(op_reg_read),
    reg_write: Some(op_reg_write),
    mem_read: Some(op_mem_read),
    mem_write: Some(op_mem_write),
    run: Some(op_run),
    add_code_hook: Some(op_add_code_hook),
};

#[no_mangle]
pub unsafe extern "C" fn arm_runtime_create_dynarmic(memory: *mut GuestMemory) -> *mut ArmRuntime {
    if memory.is_null() {
        return ptr::null_mut();
    }
    let backend = match Backend::new(memory) {
        Some(b) => Box::into_raw(Box::new(b)),
        None => return ptr::null_mut(),
    };
    let rt = arm_runtime_alloc(&OPS, ARM_BACKEND_DYNARMIC, memory, backend as *mut std::ffi::c_void);
    if rt.is_null() {
        drop(Box::from_raw(backend));
        return ptr::null_mut();
    }
    let backend_ref = &*backend;
    backend_ref.shared.runtime.store(rt as usize, Ordering::Relaxed);
    let ret_svc = RETURN_SVC;
    if !guest_memory_write(
        memory,
        RETURN_SENTINEL,
        &ret_svc as *const u32 as *const std::ffi::c_void,
        size_of::<u32>(),
    ) {
        op_destroy(rt);
        return ptr::null_mut();
    }
    rt
}
