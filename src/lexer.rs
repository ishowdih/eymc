#[derive(Debug, Clone, PartialEq)]
pub enum TokKind {
    Ident,
    Number,
    Str,
    Op,
    Newline,
    Indent,
    Dedent,
    End,
}

#[derive(Debug, Clone)]
pub struct Token {
    pub kind: TokKind,
    pub text: String,
    pub is_float: bool,
    pub ival: i64,
    pub fval: f64,
    pub line: usize,
}

pub struct LexError {
    pub msg: String,
}

impl LexError {
    fn new(filename: &str, line: usize, msg: &str) -> Self {
        LexError { msg: format!("{}:{}: lex error: {}", filename, line, msg) }
    }
}

struct Lexer<'a> {
    src: &'a [char],
    filename: &'a str,
    pos: usize,
    line: usize,
    indent_stack: Vec<usize>,
    out: Vec<Token>,
    at_line_start: bool,
}

impl<'a> Lexer<'a> {
    fn new(src: &'a [char], filename: &'a str) -> Self {
        Lexer { src, filename, pos: 0, line: 1, indent_stack: vec![0], out: Vec::new(), at_line_start: true }
    }

    fn peek(&self, off: usize) -> char {
        let p = self.pos + off;
        if p < self.src.len() { self.src[p] } else { '\0' }
    }

    fn advance(&mut self) -> char {
        if self.pos < self.src.len() {
            let c = self.src[self.pos];
            self.pos += 1;
            c
        } else {
            '\0'
        }
    }

    fn err(&self, msg: &str) -> LexError {
        LexError::new(self.filename, self.line, msg)
    }

    fn push(&mut self, kind: TokKind, text: &str) {
        self.out.push(Token {
            kind,
            text: text.to_string(),
            is_float: false,
            ival: 0,
            fval: 0.0,
            line: self.line,
        });
    }

    fn handle_indentation(&mut self) -> Result<(), LexError> {
        let mut col = 0usize;
        loop {
            let c = self.peek(0);
            if c == ' ' {
                col += 1;
                self.pos += 1;
            } else if c == '\t' {
                return Err(self.err("tabs are not supported for indentation; use spaces"));
            } else {
                break;
            }
        }
        let c = self.peek(0);
        if c == '\n' || c == '\0' || c == '#' {
            return Ok(());
        }

        if col > *self.indent_stack.last().unwrap() {
            self.indent_stack.push(col);
            self.push(TokKind::Indent, "");
        } else {
            while col < *self.indent_stack.last().unwrap() {
                self.indent_stack.pop();
                self.push(TokKind::Dedent, "");
            }
            if col != *self.indent_stack.last().unwrap() {
                return Err(self.err("inconsistent indentation"));
            }
        }
        Ok(())
    }

    fn lex_string(&mut self, quote: char) -> Result<(), LexError> {
        let mut s = String::new();
        let start_line = self.line;
        self.advance(); 
        loop {
            let c = self.peek(0);
            if c == '\0' || c == '\n' {
                self.line = start_line;
                return Err(self.err("unterminated string literal"));
            }
            if c == quote {
                self.advance();
                break;
            }
            if c == '\\' {
                self.advance();
                let e = self.advance();
                match e {
                    'n' => s.push('\n'),
                    't' => s.push('\t'),
                    'r' => s.push('\r'),
                    '\\' => s.push('\\'),
                    '\'' => s.push('\''),
                    '"' => s.push('"'),
                    '0' => s.push('\0'),
                    _ => s.push(e),
                }
            } else {
                s.push(c);
                self.advance();
            }
        }
        self.out.push(Token {
            kind: TokKind::Str,
            text: s,
            is_float: false,
            ival: 0,
            fval: 0.0,
            line: start_line,
        });
        Ok(())
    }

    fn lex_number(&mut self) -> Result<(), LexError> {
        let start_line = self.line;
        let mut s = String::new();
        let mut is_float = false;
        while self.peek(0).is_ascii_digit() {
            s.push(self.advance());
        }
        if self.peek(0) == '.' && self.peek(1).is_ascii_digit() {
            is_float = true;
            s.push(self.advance());
            while self.peek(0).is_ascii_digit() {
                s.push(self.advance());
            }
        }
        if self.peek(0) == 'e' || self.peek(0) == 'E' {
            let save = self.pos;
            let mut exp = String::new();
            exp.push(self.advance());
            if self.peek(0) == '+' || self.peek(0) == '-' {
                exp.push(self.advance());
            }
            if self.peek(0).is_ascii_digit() {
                is_float = true;
                while self.peek(0).is_ascii_digit() {
                    exp.push(self.advance());
                }
                s.push_str(&exp);
            } else {
                self.pos = save; 
            }
        }
        let mut t = Token {
            kind: TokKind::Number,
            text: s.clone(),
            is_float,
            ival: 0,
            fval: 0.0,
            line: start_line,
        };
        if is_float {
            t.fval = s.parse::<f64>().map_err(|_| self.err(&format!("bad number literal '{}'", s)))?;
        } else {
            t.ival = s.parse::<i64>().map_err(|_| self.err(&format!("bad number literal '{}'", s)))?;
        }
        self.out.push(t);
        Ok(())
    }

    fn run(mut self) -> Result<Vec<Token>, LexError> {
        loop {
            if self.at_line_start {
                self.handle_indentation()?;
                self.at_line_start = false;
            }
            let c = self.peek(0);
            if c == '\0' {
                break;
            }
            if c == '#' {
                while self.peek(0) != '\n' && self.peek(0) != '\0' {
                    self.advance();
                }
                continue;
            }
            if c == '\n' {
                let back_kind = self.out.last().map(|t| t.kind.clone());
                let dup = matches!(
                    back_kind,
                    Some(TokKind::Newline) | Some(TokKind::Indent) | Some(TokKind::Dedent) | None
                );
                if !dup {
                    self.push(TokKind::Newline, "");
                }
                self.advance();
                self.line += 1;
                self.at_line_start = true;
                continue;
            }
            if c == '\\' && self.peek(1) == '\n' {
                self.advance();
                self.advance();
                self.line += 1;
                continue; 
            }
            if c == ' ' || c == '\r' {
                self.advance();
                continue;
            }
            if c == '"' || c == '\'' {
                self.lex_string(c)?;
                continue;
            }
            if c.is_ascii_digit() {
                self.lex_number()?;
                continue;
            }
            if c.is_ascii_alphabetic() || c == '_' {
                let mut s = String::new();
                let start_line = self.line;
                while self.peek(0).is_ascii_alphanumeric() || self.peek(0) == '_' {
                    s.push(self.advance());
                }
                self.out.push(Token {
                    kind: TokKind::Ident,
                    text: s,
                    is_float: false,
                    ival: 0,
                    fval: 0.0,
                    line: start_line,
                });
                continue;
            }
            let two_chars: [(&str, &str); 11] = [
                ("==", ""), ("!=", ""), ("<=", ""), (">=", ""), ("**", ""), ("//", ""),
                ("+=", ""), ("-=", ""), ("*=", ""), ("/=", ""), ("%=", ""),
            ];
            let two: String = [c, self.peek(1)].iter().collect();
            let mut matched = false;
            for (op, _) in two_chars.iter() {
                if &two == op {
                    self.push(TokKind::Op, op);
                    self.advance();
                    self.advance();
                    matched = true;
                    break;
                }
            }
            if matched {
                continue;
            }
            let singles = "+-*/%()[]{}:,.<>=";
            if singles.contains(c) {
                self.push(TokKind::Op, &c.to_string());
                self.advance();
                continue;
            }
            return Err(self.err(&format!("unexpected character '{}'", c)));
        }
        let back_is_newline = self.out.last().map(|t| t.kind == TokKind::Newline).unwrap_or(true);
        if !back_is_newline {
            self.push(TokKind::Newline, "");
        }
        while self.indent_stack.len() > 1 {
            self.indent_stack.pop();
            self.push(TokKind::Dedent, "");
        }
        self.push(TokKind::End, "");
        Ok(self.out)
    }
}

pub fn lex(source: &str, filename: &str) -> Result<Vec<Token>, LexError> {
    let chars: Vec<char> = source.chars().collect();
    let lx = Lexer::new(&chars, filename);
    lx.run()
}