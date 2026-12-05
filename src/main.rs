mod ast;
mod codegen;
mod lexer;
mod parser;

use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode};

const USAGE: &str = "\
eymc -- Eymenium AOT compiler (transpiles to C, then compiles natively)

USAGE:
    eymc <input.eym> [options]

OPTIONS:
    -o, --output <path>   output binary path (default: input stem)
    --emit-c <path>       also write the generated C code to <path>
    -r, --run             compile to a temporary binary and execute it
    --cc <command>        C compiler to use (default: $EYMC_CC or \"cc\")
    -O <level>            optimization level passed to the C compiler (default: 2)
    -h, --help            show this help
";

struct Options {
    input: PathBuf,
    output: Option<PathBuf>,
    emit_c: Option<PathBuf>,
    run: bool,
    cc: String,
    opt: String,
}

fn fail(msg: &str) -> ! {
    eprintln!("eymc: error: {}", msg);
    std::process::exit(1);
}

fn parse_args() -> Options {
    let mut opts = Options {
        input: PathBuf::new(),
        output: None,
        emit_c: None,
        run: false,
        cc: String::new(),
        opt: "2".to_string(),
    };
    let args: Vec<String> = env::args().skip(1).collect();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        match a.as_str() {
            "-h" | "--help" => {
                print!("{}", USAGE);
                std::process::exit(0);
            }
            "-o" | "--output" => {
                i += 1;
                if i >= args.len() {
                    fail(&format!("{} requires a path", a));
                }
                opts.output = Some(PathBuf::from(&args[i]));
            }
            "--emit-c" => {
                i += 1;
                if i >= args.len() {
                    fail("--emit-c requires a path");
                }
                opts.emit_c = Some(PathBuf::from(&args[i]));
            }
            "--cc" => {
                i += 1;
                if i >= args.len() {
                    fail("--cc requires a compiler command");
                }
                opts.cc = args[i].clone();
            }
            "-r" | "--run" => opts.run = true,
            "-O" => {
                i += 1;
                if i >= args.len() {
                    fail("-O requires a level (0/1/2/3/s)");
                }
                opts.opt = args[i].clone();
            }
            _ if a.starts_with('-') => fail(&format!("unknown option '{}'", a)),
            _ => {
                if !opts.input.as_os_str().is_empty() {
                    fail("multiple input files given");
                }
                opts.input = PathBuf::from(a);
            }
        }
        i += 1;
    }
    if opts.input.as_os_str().is_empty() {
        eprint!("{}", USAGE);
        std::process::exit(1);
    }
    if opts.cc.is_empty() {
        opts.cc = env::var("EYMC_CC").unwrap_or_else(|_| "cc".to_string());
    }
    opts
}

fn default_output(input: &Path) -> PathBuf {
    let stem = input
        .file_stem()
        .map(|s| s.to_string_lossy().into_owned())
        .unwrap_or_else(|| "a.out".to_string());
    PathBuf::from(stem)
}

fn compile_to_c(opts: &Options) -> String {
    let source = match fs::read_to_string(&opts.input) {
        Ok(s) => s,
        Err(err) => fail(&format!("cannot read {}: {}", opts.input.display(), err)),
    };
    let filename = opts.input.display().to_string();

    let tokens = match lexer::lex(&source, &filename) {
        Ok(t) => t,
        Err(err) => {
            eprintln!("{}", err.msg);
            std::process::exit(1);
        }
    };
    let program = match parser::parse_program(tokens, &filename) {
        Ok(p) => p,
        Err(err) => {
            eprintln!("{}", err.msg);
            std::process::exit(1);
        }
    };

    let base_dir = opts
        .input
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .map(|p| p.display().to_string())
        .unwrap_or_default();

    let mut cg = codegen::Codegen::new();
    cg.set_base_dir(base_dir);
    match cg.compile_program(&program, &filename) {
        Ok(c) => c,
        Err(err) => {
            eprintln!("eymc: {}", err.msg);
            std::process::exit(1);
        }
    }
}

fn invoke_cc(opts: &Options, c_path: &Path, out_path: &Path) {
    let status = Command::new(&opts.cc)
        .arg(format!("-O{}", opts.opt))
        .arg("-x")
        .arg("c")
        .arg(c_path)
        .arg("-lm")
        .arg("-o")
        .arg(out_path)
        .status();
    match status {
        Ok(st) if st.success() => {}
        Ok(_) => {
            let _ = fs::remove_file(out_path);
            std::process::exit(1);
        }
        Err(err) => fail(&format!("cannot invoke C compiler '{}': {}", opts.cc, err)),
    }
}

fn main() -> ExitCode {
    let opts = parse_args();
    let c_code = compile_to_c(&opts);

    if let Some(path) = &opts.emit_c {
        if let Err(err) = fs::write(path, &c_code) {
            fail(&format!("cannot write {}: {}", path.display(), err));
        }
    }

    let out_path = opts
        .output
        .clone()
        .unwrap_or_else(|| default_output(&opts.input));

    let c_path: PathBuf = match &opts.emit_c {
        Some(p) => p.clone(),
        None => {
            let name = format!(
                "eymc_{}_{}.c",
                opts.input
                    .file_stem()
                    .map(|s| s.to_string_lossy().into_owned())
                    .unwrap_or_else(|| "prog".to_string()),
                std::process::id()
            );
            env::temp_dir().join(name)
        }
    };
    if opts.emit_c.is_none() {
        if let Err(err) = fs::write(&c_path, &c_code) {
            fail(&format!("cannot write temporary file {}: {}", c_path.display(), err));
        }
    }

    invoke_cc(&opts, &c_path, &out_path);

    if opts.emit_c.is_none() {
        let _ = fs::remove_file(&c_path);
    }

    if opts.run {
        match Command::new(&out_path).status() {
            Ok(st) => return ExitCode::from(st.code().unwrap_or(1) as u8),
            Err(err) => fail(&format!("cannot run {}: {}", out_path.display(), err)),
        }
    }

    println!("eymc: wrote {}", out_path.display());
    ExitCode::SUCCESS
}
