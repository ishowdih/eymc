use crate::ast::*;
use crate::lexer::{TokKind, Token};

pub struct ParseError {
    pub msg: String,
}

struct Parser {
    toks: Vec<Token>,
    pos: usize,
    filename: String,
}

fn e(line: usize, kind: ExprKind) -> Expr {
    Expr { line, kind }
}

fn s(line: usize, kind: StmtKind) -> Stmt {
    Stmt { line, kind }
}

impl Parser {
    fn cur(&self) -> &Token {
        &self.toks[self.pos.min(self.toks.len() - 1)]
    }

    fn is_end(&self) -> bool {
        self.cur().kind == TokKind::End
    }

    fn err(&self, msg: &str) -> ParseError {
        ParseError {
            msg: format!(
                "{}:{}: parse error: {} (near '{}')",
                self.filename,
                self.cur().line,
                msg,
                self.cur().text
            ),
        }
    }

    fn is_kw(&self, kw: &str) -> bool {
        self.cur().kind == TokKind::Ident && self.cur().text == kw
    }

    fn is_op(&self, op: &str) -> bool {
        self.cur().kind == TokKind::Op && self.cur().text == op
    }

    fn advance(&mut self) -> Token {
        let t = self.cur().clone();
        if self.pos + 1 < self.toks.len() {
            self.pos += 1;
        }
        t
    }

    fn expect_op(&mut self, op: &str) -> Result<(), ParseError> {
        if !self.is_op(op) {
            return Err(self.err(&format!("expected '{}'", op)));
        }
        self.advance();
        Ok(())
    }

    fn expect_kw(&mut self, kw: &str) -> Result<(), ParseError> {
        if !self.is_kw(kw) {
            return Err(self.err(&format!("expected '{}'", kw)));
        }
        self.advance();
        Ok(())
    }

    fn expect_ident(&mut self) -> Result<String, ParseError> {
        if self.cur().kind != TokKind::Ident {
            return Err(self.err("expected identifier"));
        }
        Ok(self.advance().text)
    }

    fn expect_newline(&mut self) -> Result<(), ParseError> {
        if self.cur().kind == TokKind::Newline {
            self.advance();
            return Ok(());
        }
        if self.is_end() {
            return Ok(());
        }
        Err(self.err("expected end of line"))
    }

    fn skip_newlines(&mut self) {
        while self.cur().kind == TokKind::Newline {
            self.advance();
        }
    }

    fn is_reserved_word(&self, word: &str) -> bool {
        const KWS: &[&str] = &[
            "exp", "chk", "orchk", "nah", "loop", "spin", "back", "stop", "skip", "nop",
            "blueprint", "yes", "no", "null", "also", "either", "deny", "within", "same",
            "attempt", "catch", "atlast", "throw", "called", "fn", "add", "glob", "nloc",
            "remove", "ensure",
        ];
        KWS.contains(&word)
    }


    fn parse_program(&mut self) -> Result<Block, ParseError> {
        let mut prog: Block = Vec::new();
        self.skip_newlines();
        while !self.is_end() {
            prog.push(self.parse_statement()?);
            self.skip_newlines();
        }
        Ok(prog)
    }

    fn parse_block(&mut self) -> Result<Block, ParseError> {
        self.skip_newlines();
        if self.cur().kind != TokKind::Indent {
            return Err(self.err("expected an indented block"));
        }
        self.advance(); 
        let mut blk: Block = Vec::new();
        self.skip_newlines();
        while self.cur().kind != TokKind::Dedent {
            if self.is_end() {
                return Err(self.err("unexpected end of file inside block"));
            }
            blk.push(self.parse_statement()?);
            self.skip_newlines();
        }
        self.advance(); 
        Ok(blk)
    }


    fn parse_statement(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        if self.is_kw("chk") {
            return self.parse_if();
        }
        if self.is_kw("spin") {
            return self.parse_while();
        }
        if self.is_kw("loop") {
            return self.parse_for();
        }
        if self.is_kw("exp") {
            return self.parse_func_def();
        }
        if self.is_kw("blueprint") {
            return self.parse_class_def();
        }
        if self.is_kw("attempt") {
            return self.parse_try();
        }
        if self.is_kw("back") {
            return self.parse_return();
        }
        if self.is_kw("stop") {
            self.advance();
            self.expect_newline()?;
            return Ok(s(line, StmtKind::Break));
        }
        if self.is_kw("skip") {
            self.advance();
            self.expect_newline()?;
            return Ok(s(line, StmtKind::Continue));
        }
        if self.is_kw("nop") {
            self.advance();
            self.expect_newline()?;
            return Ok(s(line, StmtKind::Pass));
        }
        if self.is_kw("throw") {
            return self.parse_throw();
        }
        if self.is_kw("add") {
            return self.parse_import();
        }
        if self.is_kw("glob") {
            return self.parse_name_list(true);
        }
        if self.is_kw("nloc") {
            return self.parse_name_list(false);
        }
        if self.is_kw("remove") {
            return self.parse_del();
        }
        if self.is_kw("ensure") {
            return self.parse_assert();
        }
        self.parse_expr_or_assign_statement()
    }

    fn parse_if(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("chk")?;
        let cond = self.parse_expr()?;
        self.expect_op(":")?;
        let then_block = self.parse_block()?;
        if self.is_kw("orchk") {

            self.advance();
            let elif = self.parse_if_tail()?;
            return Ok(s(
                line,
                StmtKind::If {
                    cond,
                    then_block,
                    else_block: None,
                    else_if: Some(Box::new(elif)),
                },
            ));
        } else if self.is_kw("nah") {
            self.advance();
            self.expect_op(":")?;
            let else_block = self.parse_block()?;
            return Ok(s(line, StmtKind::If { cond, then_block, else_block: Some(else_block), else_if: None }));
        }
        Ok(s(line, StmtKind::If { cond, then_block, else_block: None, else_if: None }))
    }

    fn parse_if_tail(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        let cond = self.parse_expr()?;
        self.expect_op(":")?;
        let then_block = self.parse_block()?;
        if self.is_kw("orchk") {
            self.advance();
            let elif = self.parse_if_tail()?;
            return Ok(s(
                line,
                StmtKind::If {
                    cond,
                    then_block,
                    else_block: None,
                    else_if: Some(Box::new(elif)),
                },
            ));
        } else if self.is_kw("nah") {
            self.advance();
            self.expect_op(":")?;
            let else_block = self.parse_block()?;
            return Ok(s(line, StmtKind::If { cond, then_block, else_block: Some(else_block), else_if: None }));
        }
        Ok(s(line, StmtKind::If { cond, then_block, else_block: None, else_if: None }))
    }

    fn parse_while(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("spin")?;
        let cond = self.parse_expr()?;
        self.expect_op(":")?;
        let body = self.parse_block()?;
        Ok(s(line, StmtKind::While { cond, body }))
    }

    fn parse_for(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("loop")?;
        let var = self.expect_ident()?;
        self.expect_kw("within")?;
        let iter = self.parse_expr()?;
        self.expect_op(":")?;
        let body = self.parse_block()?;
        Ok(s(line, StmtKind::For { var, iter, body }))
    }

    fn parse_param_list(&mut self, with_defaults: bool) -> Result<(Vec<String>, Vec<Option<Expr>>), ParseError> {
        self.expect_op("(")?;
        let mut names = Vec::new();
        let mut defaults = Vec::new();
        while !self.is_op(")") {
            let pname = self.expect_ident()?;
            names.push(pname);
            if with_defaults {
                if self.is_op("=") {
                    self.advance();
                    defaults.push(Some(self.parse_expr()?));
                } else {
                    defaults.push(None);
                }
            }
            if self.is_op(",") {
                self.advance();
            } else {
                break;
            }
        }
        self.expect_op(")")?;
        Ok((names, defaults))
    }

    fn parse_func_def(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("exp")?;
        let name = self.expect_ident()?;
        let (params, defaults) = self.parse_param_list(true)?;
        self.expect_op(":")?;
        let body = self.parse_block()?;
        Ok(s(line, StmtKind::FuncDef { name, params, defaults, body }))
    }

    fn parse_class_def(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("blueprint")?;
        let name = self.expect_ident()?;
        let mut base = None;
        if self.is_op("(") {
            self.advance();
            if !self.is_op(")") {
                base = Some(self.expect_ident()?);
            }
            self.expect_op(")")?;
        }
        self.expect_op(":")?;
        let body = self.parse_block()?;
        Ok(s(line, StmtKind::ClassDef { name, base, body }))
    }

    fn parse_return(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("back")?;
        let mut value = None;
        if self.cur().kind != TokKind::Newline && !self.is_end() {
            value = Some(self.parse_expr()?);
        }
        self.expect_newline()?;
        Ok(s(line, StmtKind::Return(value)))
    }

    fn parse_throw(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("throw")?;
        let value = self.parse_expr()?;
        self.expect_newline()?;
        Ok(s(line, StmtKind::Throw(value)))
    }

    fn parse_import(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("add")?;
        let name = self.expect_ident()?;
        self.expect_newline()?;
        Ok(s(line, StmtKind::Import(name)))
    }

    fn parse_name_list(&mut self, global: bool) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.advance(); 
        let mut names = vec![self.expect_ident()?];
        while self.is_op(",") {
            self.advance();
            names.push(self.expect_ident()?);
        }
        self.expect_newline()?;
        Ok(s(line, if global { StmtKind::Global(names) } else { StmtKind::Nonlocal(names) }))
    }

    fn parse_del(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("remove")?;
        let target = self.parse_postfix()?;
        self.expect_newline()?;
        Ok(s(line, StmtKind::Del(target)))
    }

    fn parse_assert(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("ensure")?;
        let cond = self.parse_expr()?;
        let mut msg = None;
        if self.is_op(",") {
            self.advance();
            msg = Some(self.parse_expr()?);
        }
        self.expect_newline()?;
        Ok(s(line, StmtKind::Assert { cond, msg }))
    }

    fn parse_try(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        self.expect_kw("attempt")?;
        self.expect_op(":")?;
        let body = self.parse_block()?;
        let mut catches = Vec::new();
        while self.is_kw("catch") {
            self.advance();
            let mut cc = CatchClause {
                has_type: false,
                type_name: String::new(),
                has_bind: false,
                bind_name: String::new(),
                body: Vec::new(),
            };
            if self.is_kw("called") {
                self.advance();
                cc.has_bind = true;
                cc.bind_name = self.expect_ident()?;
            } else if self.cur().kind == TokKind::Ident && !self.is_op(":") {
                cc.has_type = true;
                cc.type_name = self.expect_ident()?;
                if self.is_kw("called") {
                    self.advance();
                    cc.has_bind = true;
                    cc.bind_name = self.expect_ident()?;
                }
            }
            self.expect_op(":")?;
            cc.body = self.parse_block()?;
            catches.push(cc);
        }
        if catches.is_empty() && !self.is_kw("atlast") {
            return Err(self.err("'attempt' needs at least one 'catch' or an 'atlast'"));
        }
        let mut finally_block = None;
        if self.is_kw("atlast") {
            self.advance();
            self.expect_op(":")?;
            finally_block = Some(self.parse_block()?);
        }
        Ok(s(line, StmtKind::Try { body, catches, finally_block }))
    }

    fn parse_expr_or_assign_statement(&mut self) -> Result<Stmt, ParseError> {
        let line = self.cur().line;
        let lhs = self.parse_expr()?;
        const AUGS: [&str; 5] = ["+=", "-=", "*=", "/=", "%="];
        if self.is_op("=") {
            self.advance();
            let value = self.parse_expr()?;
            self.expect_newline()?;
            return Ok(s(line, StmtKind::Assign { aug: None, target: lhs, value }));
        }
        for a in AUGS.iter() {
            if self.is_op(a) {
                self.advance();
                let value = self.parse_expr()?;
                self.expect_newline()?;
                let aug = a[..a.len() - 1].to_string(); 
                return Ok(s(line, StmtKind::Assign { aug: Some(aug), target: lhs, value }));
            }
        }
        self.expect_newline()?;
        Ok(s(line, StmtKind::ExprStmt(lhs)))
    }

    fn parse_expr(&mut self) -> Result<Expr, ParseError> {
        if self.is_kw("fn") {
            let line = self.cur().line;
            self.advance();
            let (params, _) = self.parse_param_list(false)?;
            self.expect_op(":")?;
            let body = self.parse_expr()?;
            return Ok(e(line, ExprKind::Lambda { params, body: Box::new(body) }));
        }
        self.parse_or()
    }

    fn parse_or(&mut self) -> Result<Expr, ParseError> {
        let mut left = self.parse_and()?;
        while self.is_kw("either") {
            let line = self.cur().line;
            self.advance();
            let rhs = self.parse_and()?;
            left = e(line, ExprKind::Bin { op: "either".into(), lhs: Box::new(left), rhs: Box::new(rhs) });
        }
        Ok(left)
    }

    fn parse_and(&mut self) -> Result<Expr, ParseError> {
        let mut left = self.parse_not()?;
        while self.is_kw("also") {
            let line = self.cur().line;
            self.advance();
            let rhs = self.parse_not()?;
            left = e(line, ExprKind::Bin { op: "also".into(), lhs: Box::new(left), rhs: Box::new(rhs) });
        }
        Ok(left)
    }

    fn parse_not(&mut self) -> Result<Expr, ParseError> {
        if self.is_kw("deny") {
            let line = self.cur().line;
            self.advance();
            let inner = self.parse_not()?;
            return Ok(e(line, ExprKind::Unary { op: "deny".into(), expr: Box::new(inner) }));
        }
        self.parse_comparison()
    }

    fn parse_comparison(&mut self) -> Result<Expr, ParseError> {
        let mut left = self.parse_additive()?;
        const OPS: [&str; 6] = ["==", "!=", "<=", ">=", "<", ">"];
        loop {
            let mut matched = false;
            for o in OPS.iter() {
                if self.is_op(o) {
                    let line = self.cur().line;
                    self.advance();
                    let rhs = self.parse_additive()?;
                    left = e(line, ExprKind::Bin { op: o.to_string(), lhs: Box::new(left), rhs: Box::new(rhs) });
                    matched = true;
                    break;
                }
            }
            if !matched {
                if self.is_kw("within") || self.is_kw("same") {
                    let line = self.cur().line;
                    let op = self.cur().text.clone();
                    self.advance();
                    let rhs = self.parse_additive()?;
                    left = e(line, ExprKind::Bin { op, lhs: Box::new(left), rhs: Box::new(rhs) });
                    continue;
                }
                break;
            }
        }
        Ok(left)
    }

    fn parse_additive(&mut self) -> Result<Expr, ParseError> {
        let mut left = self.parse_term()?;
        while self.is_op("+") || self.is_op("-") {
            let line = self.cur().line;
            let op = self.cur().text.clone();
            self.advance();
            let rhs = self.parse_term()?;
            left = e(line, ExprKind::Bin { op, lhs: Box::new(left), rhs: Box::new(rhs) });
        }
        Ok(left)
    }

    fn parse_term(&mut self) -> Result<Expr, ParseError> {
        let mut left = self.parse_unary()?;
        while self.is_op("*") || self.is_op("/") || self.is_op("%") || self.is_op("//") {
            let line = self.cur().line;
            let op = self.cur().text.clone();
            self.advance();
            let rhs = self.parse_unary()?;
            left = e(line, ExprKind::Bin { op, lhs: Box::new(left), rhs: Box::new(rhs) });
        }
        Ok(left)
    }

    fn parse_unary(&mut self) -> Result<Expr, ParseError> {
        if self.is_op("-") {
            let line = self.cur().line;
            self.advance();
            let inner = self.parse_unary()?;
            return Ok(e(line, ExprKind::Unary { op: "-".into(), expr: Box::new(inner) }));
        }
        self.parse_power()
    }

    fn parse_power(&mut self) -> Result<Expr, ParseError> {
        let left = self.parse_postfix()?;
        if self.is_op("**") {
            let line = self.cur().line;
            self.advance();
            let rhs = self.parse_unary()?; 
            return Ok(e(line, ExprKind::Bin { op: "**".into(), lhs: Box::new(left), rhs: Box::new(rhs) }));
        }
        Ok(left)
    }

    fn parse_postfix(&mut self) -> Result<Expr, ParseError> {
        let mut expr = self.parse_primary()?;
        loop {
            if self.is_op(".") {
                let line = self.cur().line;
                self.advance();
                let name = self.expect_ident()?;
                expr = e(line, ExprKind::Attr { obj: Box::new(expr), name });
            } else if self.is_op("[") {
                let line = self.cur().line;
                self.advance();
                let idx = self.parse_expr()?;
                self.expect_op("]")?;
                expr = e(line, ExprKind::Index { obj: Box::new(expr), idx: Box::new(idx) });
            } else if self.is_op("(") {
                let line = self.cur().line;
                self.advance();
                let mut args = Vec::new();
                while !self.is_op(")") {
                    args.push(self.parse_expr()?);
                    if self.is_op(",") {
                        self.advance();
                    } else {
                        break;
                    }
                }
                self.expect_op(")")?;
                expr = e(line, ExprKind::Call { callee: Box::new(expr), args });
            } else {
                break;
            }
        }
        Ok(expr)
    }

    fn parse_primary(&mut self) -> Result<Expr, ParseError> {
        let line = self.cur().line;
        if self.cur().kind == TokKind::Number {
            let t = self.advance();
            return Ok(if t.is_float { e(line, ExprKind::NumFloat(t.fval)) } else { e(line, ExprKind::NumInt(t.ival)) });
        }
        if self.cur().kind == TokKind::Str {
            let t = self.advance();
            return Ok(e(line, ExprKind::Str(t.text)));
        }
        if self.is_kw("yes") || self.is_kw("no") {
            let b = self.is_kw("yes");
            self.advance();
            return Ok(e(line, ExprKind::Bool(b)));
        }
        if self.is_kw("null") {
            self.advance();
            return Ok(e(line, ExprKind::Null));
        }
        if self.is_op("(") {
            self.advance();
            let inner = self.parse_expr()?;
            self.expect_op(")")?;
            return Ok(inner);
        }
        if self.is_op("[") {
            return self.parse_list_lit_or_comp();
        }
        if self.is_op("{") {
            return self.parse_dict_lit();
        }
        if self.cur().kind == TokKind::Ident {
            if self.is_reserved_word(&self.cur().text) {
                return Err(self.err(&format!("unexpected keyword '{}' in expression", self.cur().text)));
            }
            let t = self.advance();
            return Ok(e(line, ExprKind::Ident(t.text)));
        }
        Err(self.err("unexpected token in expression"))
    }

    fn parse_list_lit_or_comp(&mut self) -> Result<Expr, ParseError> {
        let line = self.cur().line;
        self.expect_op("[")?;
        if self.is_op("]") {
            self.advance();
            return Ok(e(line, ExprKind::List(Vec::new())));
        }
        let first = self.parse_expr()?;
        if self.is_kw("loop") {
            self.advance();
            let var = self.expect_ident()?;
            self.expect_kw("within")?;
            let iter = self.parse_expr()?; 
            let mut cond = None;
            if self.is_kw("chk") {
                self.advance();
                cond = Some(self.parse_expr()?); 
            }
            self.expect_op("]")?;
            return Ok(e(
                line,
                ExprKind::ListComp {
                    var,
                    iter: Box::new(iter),
                    elem: Box::new(first),
                    cond: cond.map(Box::new),
                },
            ));
        }
        let mut items = vec![first];
        while self.is_op(",") {
            self.advance();
            if self.is_op("]") {
                break; 
            }
            items.push(self.parse_expr()?);
        }
        self.expect_op("]")?;
        Ok(e(line, ExprKind::List(items)))
    }

    fn parse_dict_lit(&mut self) -> Result<Expr, ParseError> {
        let line = self.cur().line;
        self.expect_op("{")?;
        let mut pairs = Vec::new();
        while !self.is_op("}") {
            let k = self.parse_expr()?;
            self.expect_op(":")?;
            let v = self.parse_expr()?;
            pairs.push((k, v));
            if self.is_op(",") {
                self.advance();
            } else {
                break;
            }
        }
        self.expect_op("}")?;
        Ok(e(line, ExprKind::Dict(pairs)))
    }
}

pub fn parse_program(tokens: Vec<Token>, filename: &str) -> Result<Block, ParseError> {
    let mut p = Parser { toks: tokens, pos: 0, filename: filename.to_string() };
    p.parse_program()
}