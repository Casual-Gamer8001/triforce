//! triforce-tool: the build's file steps on every thread (docs/rust-launcher.md, S1 and S2).
//!
//!     triforce-tool nup <file.nup> [--extract <dir> --only romfs] [--title <n|version|id>] [--jobs <n>] [--background]
//!         nx2/nup.py's listing and its romfs unpack, the same lines, files and zs_checked.json
//!     triforce-tool mirror <romfs folder> <game romfs> [--jobs <n>] [--progress] [--background]
//!         make_game.link_or_copy: the folder by hard links (a copy where the disk cannot link)
//!     triforce-tool version
//!
//! A failure is said on stderr in nup.py's words and ends with exit status 1, as nup.py's SystemExit does.

use std::ffi::OsString;
use std::path::PathBuf;
use std::process::ExitCode;

use tf_native::{default_jobs, extract, fsx, jsonx, mirror, nup::Nup, Exit};

const USAGE: &str = "usage: triforce-tool nup <file.nup> [--extract <dir> --only romfs] [--title <t>] [--jobs <n>] [--background]\n\
                     \x20      triforce-tool mirror <src> <dst> [--jobs <n>] [--progress] [--background]\n\
                     \x20      triforce-tool version";

struct Args {
    plain: Vec<OsString>,
    extract: Option<OsString>,
    only: Option<String>,
    title: Option<String>,
    jobs: Option<usize>,
    background: bool,
    progress: bool,
}

fn text(s: &OsString) -> String {
    s.to_string_lossy().into_owned()
}

fn parse(mut it: impl Iterator<Item = OsString>) -> Result<Args, Exit> {
    let mut a = Args { plain: vec![], extract: None, only: None, title: None, jobs: None, background: false, progress: false };
    let need = |it: &mut dyn Iterator<Item = OsString>, flag: &str| {
        it.next().ok_or_else(|| Exit(format!("{} needs a value\n{}", flag, USAGE)))
    };
    while let Some(arg) = it.next() {
        match arg.to_str() {
            Some("--extract") => a.extract = Some(need(&mut it, "--extract")?),
            Some("--only") => a.only = Some(text(&need(&mut it, "--only")?)),
            Some("--title") => a.title = Some(text(&need(&mut it, "--title")?)),
            Some("--jobs") => {
                let v = text(&need(&mut it, "--jobs")?);
                let n: usize = v.parse().map_err(|_| Exit(format!("--jobs takes a number, not {}", v)))?;
                a.jobs = if n == 0 { None } else { Some(n) };
            }
            Some("--background") => a.background = true,
            Some("--progress") => a.progress = true,
            Some(s) if s.starts_with("--") => return Err(Exit(format!("unknown option {}\n{}", s, USAGE))),
            _ => a.plain.push(arg),
        }
    }
    Ok(a)
}

/// nup.py main: the listing, then the unpack of the newest title's (or the asked-for title's) romfs.
fn nup(a: &Args) -> Result<(), Exit> {
    let given = a.plain.get(1).ok_or_else(|| Exit(USAGE.into()))?;
    let given_text = text(given);
    let path = PathBuf::from(given);
    if a.extract.is_some() && a.only.as_deref() != Some("romfs") {
        // (the exefs's heal and its NSO unpack stay in nx2/nup.py: only the romfs, which is all but a few MB of a package)
        return Err(Exit("triforce-tool unpacks a package's romfs only (--only romfs): nx2/nup.py unpacks its exefs".into()));
    }
    let p = Nup::open(&path, &given_text)?;
    println!("{}: {:.2} GB, {} titles, {} dirs, {} files", tf_native::nup::base_name(&given_text), p.file_size as f64 / 1e9,
             p.titles.len(), p.nd, p.nf);
    for t in &p.titles {
        let ex = p.walk(t.exefs)?;
        let ro = p.walk(t.romfs)?;
        let listed: Vec<String> = ex.iter().map(|(name, r)| format!("{} {}", name, r.size)).collect();
        println!("title {}: {:016x} v{}  exefs {} files ({})  romfs {} files, {:.2} GB", t.index, t.id, t.version, ex.len(),
                 listed.join(", "), ro.len(), ro.iter().map(|(_, r)| r.size).sum::<u64>() as f64 / 1e9);
        let same = ro.iter().filter(|(_, r)| r.size != r.stored).count();
        if same > 0 {
            println!("  ({} romfs files with two different sizes)", same);
        }
    }
    let Some(out) = &a.extract else { return Ok(()) };
    let t = p.pick_title(a.title.as_deref())?;
    let out = PathBuf::from(out);
    // (the destination's volume, an existing mount or junction included)
    let mut folder = fsx::realpath_lenient(&out);
    while !folder.is_dir() {
        match folder.parent() {
            Some(up) if up != folder => folder = up.to_path_buf(),
            _ => break,
        }
    }
    let free = fsx::free_bytes(&folder).ok_or_else(|| Exit(format!("could not read the free space of {}", fsx::shown(&folder))))?;
    println!("extracting title {} (v{}) to {} ({:.0} GB free)", t.index, t.version, text(a.extract.as_ref().unwrap()),
             free as f64 / 1e9);
    if a.background {
        fsx::lower_priority();
    }
    let done = extract::extract(&p, &path, &t, &out, "romfs", a.jobs.unwrap_or_else(default_jobs), true)?;
    println!("done: {} files written, {:.2} GB", done.files, done.bytes as f64 / 1e9);
    // (for nx2/make_game.py: the romfs .zs files as they were seen while they were written)
    let root = fsx::long_path(&fsx::realpath_lenient(&out));
    let json = jsonx::zs_checked(done.zs.files, &done.zs.damaged);
    let file = root.join("zs_checked.json");
    std::fs::write(&file, json).map_err(|e| Exit(fsx::os_error_line(&e, &fsx::shown(&file))))?;
    Ok(())
}

fn mirror_cmd(a: &Args) -> Result<(), Exit> {
    let (Some(src), Some(dst)) = (a.plain.get(1), a.plain.get(2)) else { return Err(Exit(USAGE.into())) };
    if a.background {
        fsx::lower_priority();
    }
    mirror::mirror(&PathBuf::from(src), &PathBuf::from(dst), a.jobs.unwrap_or_else(default_jobs), a.progress)?;
    Ok(())
}

fn main() -> ExitCode {
    let a = match parse(std::env::args_os().skip(1)) {
        Ok(a) => a,
        Err(e) => {
            eprintln!("{}", e);
            return ExitCode::from(2);
        }
    };
    let result = match a.plain.first().and_then(|s| s.to_str()) {
        Some("nup") => nup(&a),
        Some("mirror") => mirror_cmd(&a),
        Some("version") => {
            println!("triforce-tool {}", env!("CARGO_PKG_VERSION"));
            Ok(())
        }
        _ => Err(Exit(USAGE.into())),
    };
    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("{}", e);
            ExitCode::from(1)
        }
    }
}
