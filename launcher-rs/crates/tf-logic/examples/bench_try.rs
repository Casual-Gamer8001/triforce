//! ((Triforce, 12-07) Lab: the benchmark's second version on a real game folder, through the launcher's own code
//! (Benchmark::run_with, bench_advice::advise), without the launcher's window; prints the plan, each place and each test
//! as measured, the picks and the rows Apply would write. The game folder's options file is put back as the launcher puts
//! it back, and its saves are run from a copy.
//!
//!   cargo run --release -p tf-logic --example bench_try -- <game folder> <smooth60|high|looks> [--dlss] [--hz N]
//!       [--results <results.json>]   (advise from a run's results instead of running)
//!       [--keys key=v,...]           (rows set for the whole run: a restart setting's follow-up run, no tests)
//!       [--game-env K=V;K=V]         (more of the game's environment, e.g. HOS_WINDOW_NOACTIVATE=1)
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::{Duration, Instant};

use tf_logic::bench_advice::{self, Goal, Pc};
use tf_logic::benchmark::{bench_ini, BenchRun, Benchmark, BenchmarkProgress, RunSpec};
use tf_logic::{Cancel, TriforceContext};

fn flag(a: &[String], name: &str) -> Option<String> {
    a.iter().position(|x| x == name).and_then(|i| a.get(i + 1)).cloned()
}

fn main() -> anyhow::Result<()> {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let game = PathBuf::from(a.first().expect("the game folder"));
    let goal = Goal::from_id(a.get(1).map(String::as_str).unwrap_or("high")).expect("a goal: smooth60, high or looks");
    let pc = Pc {
        dlss: a.iter().any(|x| x == "--dlss"),
        display_hz: flag(&a, "--hz").and_then(|h| h.parse().ok()).unwrap_or_else(Benchmark::display_hz),
    };
    let now = bench_ini::read(&game.join("triforce_options.ini"));
    let keys: Vec<(String, i32)> = flag(&a, "--keys")
        .map(|k| k.split(',').filter_map(|kv| kv.split_once('=').and_then(|(k, v)| Some((k.to_string(), v.parse().ok()?)))).collect())
        .unwrap_or_default();
    let trials = if keys.is_empty() { bench_advice::plan(goal, &now, pc) } else { Vec::new() };
    println!("goal {} (target {}), PC {:?}", goal.name(pc.display_hz), goal.target(pc.display_hz), pc);
    println!("tests: {}", bench_advice::env_of(&trials));
    let t0 = Instant::now();
    let run: BenchRun = if let Some(r) = flag(&a, "--results") {
        Benchmark::read_results(std::path::Path::new(&r), Duration::ZERO)?
    } else {
        let root = std::env::temp_dir().join("triforce-bench-try");
        std::fs::create_dir_all(&root)?;
        let mut env: HashMap<String, Option<String>> = HashMap::new();
        env.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
        env.insert("TRIFORCE_TEST_GAME".into(), Some(game.to_string_lossy().into_owned()));
        if let Some(e) = flag(&a, "--game-env") {
            env.insert("TRIFORCE_BENCH_GAME_ENV".into(), Some(e));
        }
        let ctx = TriforceContext::create(Some(env), None);
        let b = Benchmark::new(&ctx);
        let last = Mutex::new(String::new());
        let progress = |p: &BenchmarkProgress| {
            let mut l = last.lock().unwrap();
            if *l != p.text {
                println!("  [{:>4.0} s] {}", t0.elapsed().as_secs_f64(), p.text);
                *l = p.text.clone();
            }
        };
        let spec = RunSpec { trials: trials.clone(), keys, seconds: Some(bench_advice::PLACE_SECONDS), ..Default::default() };
        let run = b.run_with(&game, &spec, Some(&progress), &Cancel::new())?;
        println!("results: {}  (took {:.0} s)", b.work_folder().join("results.json").display(), t0.elapsed().as_secs_f64());
        run
    };
    println!("version {}, gpu_time {:?}, tests asked {}, GPU {:?}", run.version, run.gpu_time, run.trials_asked, run.gpu);
    for p in &run.scenes {
        let w = |o: Option<&tf_logic::benchmark::Window>| {
            o.map(|w| format!("{:.1} fps, frame {:.2} gpu {:.2} prep {:.2} pipe {:.2} shader {:.2} ms", w.fps, w.frame_ms, w.gpu_ms, w.prep_ms, w.pipe_ms, w.shader_ms))
                .unwrap_or_else(|| "-".into())
        };
        println!("{}: avg {:.1}, low {:.1}, low01 {:.1}, max {:.1} ms", p.place, p.average_fps, p.one_percent_low, p.low01, p.max_ms);
        println!("    panned: {}", w(p.split.as_ref()));
        println!("    still:  {}", w(p.still.as_ref()));
        for t in &p.trials {
            println!("    {:<28} {} (applied {})", t.name, w(Some(&t.w)), t.applied);
        }
    }
    let advice = bench_advice::advise(goal, pc, &now, &run, &trials, &[]);
    println!("\neffects:");
    for e in &advice.effects {
        let per: Vec<String> = e.places.iter().map(|p| format!("{} {}", p.place, bench_advice::pct(p.ratio))).collect();
        println!("  {:<28} {:>5} {:?}  [{}]", e.trial.name, e.percent(), e.verdict, per.join(", "));
    }
    println!("\nplaces:");
    for p in &advice.places {
        println!(
            "  {:<20} low {:>5.1} -> {:>5.1}  {:?} (gpu {:.0} %, prep {:.0} %){}",
            p.name,
            p.low,
            p.low_with,
            p.limit.limit,
            p.limit.gpu_share * 100.0,
            p.limit.prep_share * 100.0,
            if p.limit.shaders { ", shaders" } else { "" }
        );
    }
    println!("\npicks: {:?}; cap {:?}; follow-ups: {:?}", advice.picks, advice.cap, advice.followups.iter().map(|t| &t.name).collect::<Vec<_>>());
    println!("verdict: {}", advice.verdict);
    for c in bench_advice::changes_of(&now, &advice.effects, &advice.picks, advice.cap) {
        println!("  apply {} {} -> {}", c.key, c.from, c.to);
    }
    Ok(())
}
