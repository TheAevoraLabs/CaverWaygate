// SPDX-License-Identifier: GPL-3.0-only
//! A single reader owns each inherited pipe. Polling avoids blocked reader
//! threads when an unrelated grandchild inherits the writer after engine exit.
use std::io::{self, Read};
#[cfg(unix)]
use std::os::fd::AsRawFd as PipeHandle;
#[cfg(windows)]
use std::os::windows::io::AsRawHandle as PipeHandle;

#[cfg(unix)]
fn available(pipe: &impl PipeHandle) -> io::Result<usize> {
    #[repr(C)]
    struct PollFd {
        fd: i32,
        events: i16,
        revents: i16,
    }
    #[cfg(target_os = "linux")]
    type Count = usize;
    #[cfg(not(target_os = "linux"))]
    type Count = u32;
    unsafe extern "C" {
        fn poll(fds: *mut PollFd, n: Count, timeout: i32) -> i32;
    }
    let mut fd = PollFd {
        fd: pipe.as_raw_fd(),
        events: 1,
        revents: 0,
    };
    // One valid pollfd, zero timeout. Nobody else consumes this read end.
    match unsafe { poll(&mut fd, 1, 0) } {
        -1 => Err(io::Error::last_os_error()),
        0 => Ok(0),
        _ => Ok(16384),
    }
}

#[cfg(windows)]
fn available(pipe: &impl PipeHandle) -> io::Result<usize> {
    use std::{ffi::c_void, ptr::null_mut};
    unsafe extern "system" {
        fn PeekNamedPipe(
            pipe: *mut c_void,
            buffer: *mut c_void,
            len: u32,
            read: *mut u32,
            available: *mut u32,
            left: *mut u32,
        ) -> i32;
    }
    let mut count = 0;
    // Query only the byte count. The child pipe remains owned by the caller.
    if unsafe {
        PeekNamedPipe(
            pipe.as_raw_handle(),
            null_mut(),
            0,
            null_mut(),
            &mut count,
            null_mut(),
        )
    } == 0
    {
        return Err(io::Error::last_os_error());
    }
    Ok(count as usize)
}

pub(crate) fn drain(
    pipe: &mut (impl Read + PipeHandle),
    mut consume: impl FnMut(&[u8]),
) -> io::Result<()> {
    let mut buf = [0; 16384];
    // Bound work even when a descendant keeps writing after the engine exits.
    for _ in 0..64 {
        match available(pipe) {
            Ok(0) => break,
            Err(e) if e.kind() == io::ErrorKind::BrokenPipe => break,
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
            Ok(n) => {
                let limit = n.min(buf.len());
                match pipe.read(&mut buf[..limit]) {
                    Ok(0) => break,
                    Ok(n) => consume(&buf[..n]),
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                    Err(e) if e.kind() == io::ErrorKind::BrokenPipe => break,
                    Err(e) => return Err(e),
                }
            }
        }
    }
    Ok(())
}

#[derive(Default)]
pub(crate) struct Lines {
    pending: Vec<u8>,
    overflow: bool,
}
impl Lines {
    pub(crate) fn pump(
        &mut self,
        pipe: &mut (impl Read + PipeHandle),
        done: bool,
        mut emit: impl FnMut(&[u8]),
    ) -> io::Result<()> {
        drain(pipe, |bytes| {
            for part in bytes.split_inclusive(|&c| c == b'\n') {
                if self.pending.len() + part.len() > 131072 {
                    self.overflow = true;
                }
                if !self.overflow {
                    self.pending.extend_from_slice(part);
                }
                if part.ends_with(b"\n") {
                    if !self.overflow {
                        emit(&self.pending);
                    }
                    self.pending.clear();
                    self.overflow = false;
                }
            }
        })?;
        if done && !self.pending.is_empty() && !self.overflow {
            emit(&self.pending);
        }
        Ok(())
    }
}
