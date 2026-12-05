#[derive(Debug, Clone)]
pub struct Expr {
    pub line: usize,
    pub kind: ExprKind,
}

#[derive(Debug, Clone)]
pub enum ExprKind {
    NumInt(i64),
    NumFloat(f64),
    Str(String),
    Bool(bool),
    Null,
    Ident(String),
    List(Vec<Expr>),
    Dict(Vec<(Expr, Expr)>),
    ListComp {
        var: String,
        iter: Box<Expr>,
        elem: Box<Expr>,
        cond: Option<Box<Expr>>,
    },
    Lambda {
        params: Vec<String>,
        body: Box<Expr>,
    },
    Unary {
        op: String, 
        expr: Box<Expr>,
    },
    Bin {
        op: String,
        lhs: Box<Expr>,
        rhs: Box<Expr>,
    },
    Index {
        obj: Box<Expr>,
        idx: Box<Expr>,
    },
    Attr {
        obj: Box<Expr>,
        name: String,
    },
    Call {
        callee: Box<Expr>,
        args: Vec<Expr>,
    },
}

#[derive(Debug, Clone)]
pub struct Stmt {
    pub line: usize,
    pub kind: StmtKind,
}

#[derive(Debug, Clone)]
pub struct CatchClause {
    pub has_type: bool,
    pub type_name: String,
    pub has_bind: bool,
    pub bind_name: String,
    pub body: Block,
}

#[derive(Debug, Clone)]
pub enum StmtKind {
    ExprStmt(Expr),
    Assign {
        aug: Option<String>,
        target: Expr,
        value: Expr,
    },
    If {
        cond: Expr,
        then_block: Block,
        else_block: Option<Block>,
        else_if: Option<Box<Stmt>>,
    },
    While {
        cond: Expr,
        body: Block,
    },
    For {
        var: String,
        iter: Expr,
        body: Block,
    },
    FuncDef {
        name: String,
        params: Vec<String>,
        defaults: Vec<Option<Expr>>,
        body: Block,
    },
    ClassDef {
        name: String,
        base: Option<String>,
        body: Block,
    },
    Return(Option<Expr>),
    Break,
    Continue,
    Pass,
    Throw(Expr),
    Try {
        body: Block,
        catches: Vec<CatchClause>,
        finally_block: Option<Block>,
    },
    Import(String),
    Global(Vec<String>),
    Nonlocal(Vec<String>),
    Del(Expr),
    Assert {
        cond: Expr,
        msg: Option<Expr>,
    },
}

pub type Block = Vec<Stmt>;