use std::error::Error;
use std::ffi::{c_char, c_int, c_void, CStr};
use std::io::{self, Write};
use std::os::windows::ffi::OsStrExt;
use std::path;
use std::ptr::{null, null_mut};

const OK: i32 = 0;
const BUFFER_TOO_SMALL: i32 = 4;
const FILES_ONLY: u32 = 1;
const DIRECTORIES_ONLY: u32 = 2;

#[repr(C)]
struct Term {
    text: *const u16,
    units: usize,
}

#[repr(C)]
struct Options {
    size: u32,
    flags: u32,
    mode: u32,
    reserved: u32,
    terms: *const Term,
    term_count: u32,
    combination: u32,
    extension: *const u16,
    extension_units: usize,
}

const _: [(); 48] = [(); std::mem::size_of::<Options>()];
type ScanCancel = Option<unsafe extern "C" fn(*mut c_void) -> c_int>;

#[link(name = "ffssw")]
extern "C" {
    fn ffssw_status_string(status: i32) -> *const c_char;
    fn ffssw_open_folder(
        root: *const u16,
        units: usize,
        cancel: ScanCancel,
        context: *mut c_void,
        out: *mut *mut c_void,
        skipped: *mut u64,
    ) -> i32;
    fn ffssw_query_create_ex(
        index: *const c_void,
        options: *const Options,
        out: *mut *mut c_void,
    ) -> i32;
    fn ffssw_query_next(
        query: *mut c_void,
        ids: *mut u32,
        capacity: usize,
        written: *mut usize,
    ) -> i32;
    fn ffssw_name_copy(
        query: *const c_void,
        id: u32,
        name: *mut u16,
        capacity: usize,
        required: *mut usize,
    ) -> i32;
    fn ffssw_query_release(query: *mut c_void);
    fn ffssw_index_release(index: *mut c_void);
}

struct Index(*mut c_void);

impl Drop for Index {
    fn drop(&mut self) {
        // This is the only owner, and the release function accepts null.
        unsafe { ffssw_index_release(self.0) };
    }
}

struct Query(*mut c_void);

impl Drop for Query {
    fn drop(&mut self) {
        // This is the only owner, and the release function accepts null.
        unsafe { ffssw_query_release(self.0) };
    }
}

fn require(operation: &str, status: i32, expected: i32) -> Result<(), String> {
    if status == expected {
        return Ok(());
    }
    // The DLL returns a pointer to a static NUL-terminated status string.
    let name = unsafe { CStr::from_ptr(ffssw_status_string(status)) };
    Err(format!(
        "{operation}: {} ({status})",
        name.to_string_lossy()
    ))
}

fn basename(query: &Query, id: u32) -> Result<String, Box<dyn Error>> {
    let mut needed = 0;
    let status = unsafe { ffssw_name_copy(query.0, id, null_mut(), 0, &mut needed) };
    require("measure basename", status, BUFFER_TOO_SMALL)?;
    let mut name = vec![0u16; needed];
    let status =
        unsafe { ffssw_name_copy(query.0, id, name.as_mut_ptr(), name.len(), &mut needed) };
    require("copy basename", status, OK)?;
    Ok(String::from_utf16(&name[..needed - 1])?)
}

fn search(
    root: &[u16],
    needle: &[u16],
    flags: u32,
    output: &mut impl Write,
) -> Result<(), Box<dyn Error>> {
    let mut index = Index(null_mut());
    let mut skipped = 0;
    let status = unsafe {
        ffssw_open_folder(
            root.as_ptr(),
            root.len(),
            None,
            null_mut(),
            &mut index.0,
            &mut skipped,
        )
    };
    require("open folder", status, OK)?;

    let term = Term {
        text: needle.as_ptr(),
        units: needle.len(),
    };
    let options = Options {
        size: std::mem::size_of::<Options>() as u32,
        flags,
        mode: 0,
        reserved: 0,
        terms: &term,
        term_count: 1,
        combination: 0,
        extension: null(),
        extension_units: 0,
    };
    let mut query = Query(null_mut());
    // The terms and their storage live through this call.
    let status = unsafe { ffssw_query_create_ex(index.0, &options, &mut query.0) };
    require("create query", status, OK)?;
    drop(index); // The query pins the snapshot.

    let mut ids = [0u32; 64];
    loop {
        let mut written = 0;
        let status =
            unsafe { ffssw_query_next(query.0, ids.as_mut_ptr(), ids.len(), &mut written) };
        require("read query", status, OK)?;
        if written == 0 {
            return Ok(());
        }
        for &id in &ids[..written] {
            writeln!(output, "{}", basename(&query, id)?)?;
        }
    }
}

fn run() -> Result<(), Box<dyn Error>> {
    let usage = "Usage: search <folder> <term> [--repeat N | --invalid-options]";
    let mut args = std::env::args_os().skip(1);
    let root: Vec<u16> = path::absolute(args.next().ok_or(usage)?)?
        .as_os_str()
        .encode_wide()
        .collect();
    let needle: Vec<u16> = args.next().ok_or(usage)?.encode_wide().collect();
    let mut repeat = 1;
    let mut flags = FILES_ONLY;
    if let Some(option) = args.next() {
        if option == "--repeat" {
            repeat = args
                .next()
                .ok_or(usage)?
                .to_str()
                .ok_or(usage)?
                .parse::<u32>()?;
        } else if option == "--invalid-options" {
            flags |= DIRECTORIES_ONLY;
        } else {
            return Err(usage.into());
        }
    }
    if repeat == 0 || args.next().is_some() {
        return Err(usage.into());
    }

    let mut output = io::stdout().lock();
    for _ in 0..repeat {
        search(&root, &needle, flags, &mut output)?;
    }
    output.flush()?;
    Ok(())
}

fn main() {
    if let Err(error) = run() {
        eprintln!("{error}");
        std::process::exit(1);
    }
}
