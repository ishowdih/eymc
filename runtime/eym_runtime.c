#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <math.h>
#include <ctype.h>
#include <errno.h>

#ifdef _WIN32
#ifndef ssize_t
#define ssize_t long long
#endif
#endif


static void* eym_xmalloc(size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) { fprintf(stderr, "eymc runtime: out of memory\n"); exit(1); }
    return p;
}

static void* eym_xrealloc(void* p, size_t n) {
    void* q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "eymc runtime: out of memory\n"); exit(1); }
    return q;
}

static char* eym_strdup_n(const char* s, long long len) {
    char* p = (char*)eym_xmalloc((size_t)len + 1);
    memcpy(p, s, (size_t)len);
    p[len] = 0;
    return p;
}

static char* eym_strdup(const char* s) { return eym_strdup_n(s, (long long)strlen(s)); }

typedef struct SB { char* data; size_t len, cap; } SB;

static void sb_init(SB* sb) { sb->data = NULL; sb->len = 0; sb->cap = 0; }

static void sb_addn(SB* sb, const char* s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 32;
        while (sb->len + n + 1 > nc) nc *= 2;
        sb->data = (char*)eym_xrealloc(sb->data, nc);
        sb->cap = nc;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = 0;
}

static void sb_addc(SB* sb, char c) { sb_addn(sb, &c, 1); }
static void sb_adds(SB* sb, const char* s) { sb_addn(sb, s, strlen(s)); }


typedef struct Value Value;
typedef struct Env Env;
typedef struct StrObj StrObj;
typedef struct ListObj ListObj;
typedef struct DictObj DictObj;
typedef struct FuncObj FuncObj;
typedef struct ClassObj ClassObj;
typedef struct InstObj InstObj;
typedef struct RangeObj RangeObj;

typedef Value (*NativeFn)(Value* args, int n);
typedef Value (*UserCode)(Env* env);
typedef Value (*DefaultFn)(Env* env);

enum {
    V_NULL, V_BOOL, V_INT, V_FLOAT, V_STR, V_LIST, V_DICT,
    V_FUNC, V_CLASS, V_INST, V_NATIVE, V_RANGE
};

struct RangeObj { long long start, stop, step; };
struct Value {
    unsigned char tag;
    union {
        int b;
        long long i;
        double f;
        StrObj* s;
        ListObj* l;
        DictObj* d;
        FuncObj* fn;
        ClassObj* c;
        InstObj* inst;
        NativeFn nat;
        RangeObj r;
    } u;
};

typedef struct DictEntry { char* key; long long klen; Value val; } DictEntry;

struct StrObj { long long len; char* data; };
struct ListObj { Value* items; long long len, cap; };
struct DictObj { DictEntry* entries; long long len, cap; };

struct FuncObj {
    char* name;
    long long nparams;
    char** params;      
    DefaultFn* defs;    
    long long ndefs;
    UserCode code;
    Env* closure;
    InstObj* selfbind;
};

struct ClassObj {
    char* name;
    ClassObj* parent;  
    char** mnames; FuncObj** methods; long long nmethods, mcap;
    DictObj* classvars;
};

struct InstObj { ClassObj* cls; DictObj* fields; };

static const char* value_kind(const Value* v);
static char* vtostr(const Value* v, int repr);
static void eym_throw_error(const char* type, const char* msg, int line);
static void eym_name_error(const char* name, int line);
static void eym_name_error_nonlocal(const char* name, int line);
static Value eym_get_attr(Value obj, const char* name, int line);
static void sig_raise(int code, Value payload);

static Value v_null(void) { Value v; v.tag = V_NULL; v.u.i = 0; return v; }
static Value v_bool(int b) { Value v; v.tag = V_BOOL; v.u.b = b ? 1 : 0; return v; }
static Value v_int(long long i) { Value v; v.tag = V_INT; v.u.i = i; return v; }
static Value v_float(double f) { Value v; v.tag = V_FLOAT; v.u.f = f; return v; }
static Value v_native(NativeFn fn) { Value v; v.tag = V_NATIVE; v.u.nat = fn; return v; }
static Value v_range(long long a, long long b, long long c) {
    Value v; v.tag = V_RANGE; v.u.r.start = a; v.u.r.stop = b; v.u.r.step = c; return v;
}

static StrObj* str_new(const char* data, long long len) {
    StrObj* s = (StrObj*)eym_xmalloc(sizeof(StrObj));
    s->len = len;
    s->data = eym_strdup_n(data, len);
    return s;
}

static Value v_str_n(const char* data, long long len) {
    Value v; v.tag = V_STR; v.u.s = str_new(data, len); return v;
}

static Value v_str(const char* cstr) { return v_str_n(cstr, (long long)strlen(cstr)); }

static ListObj* list_new(void) {
    ListObj* l = (ListObj*)eym_xmalloc(sizeof(ListObj));
    l->items = NULL; l->len = 0; l->cap = 0;
    return l;
}

static void list_push(ListObj* l, Value v) {
    if (l->len >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->items = (Value*)eym_xrealloc(l->items, sizeof(Value) * (size_t)l->cap);
    }
    l->items[l->len++] = v;
}

static Value v_list(ListObj* l) { Value v; v.tag = V_LIST; v.u.l = l; return v; }

static DictObj* dict_new(void) {
    DictObj* d = (DictObj*)eym_xmalloc(sizeof(DictObj));
    d->entries = NULL; d->len = 0; d->cap = 0;
    return d;
}

static Value v_dict(DictObj* d) { Value v; v.tag = V_DICT; v.u.d = d; return v; }

static Value* dict_get_n(DictObj* d, const char* key, long long klen) {
    for (long long i = 0; i < d->len; i++) {
        if (d->entries[i].klen == klen && memcmp(d->entries[i].key, key, (size_t)klen) == 0)
            return &d->entries[i].val;
    }
    return NULL;
}

static Value* dict_get(DictObj* d, const char* ckey) {
    return dict_get_n(d, ckey, (long long)strlen(ckey));
}

static void dict_set_n(DictObj* d, const char* key, long long klen, Value v) {
    Value* existing = dict_get_n(d, key, klen);
    if (existing) { *existing = v; return; }
    if (d->len >= d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->entries = (DictEntry*)eym_xrealloc(d->entries, sizeof(DictEntry) * (size_t)d->cap);
    }
    d->entries[d->len].key = eym_strdup_n(key, klen);
    d->entries[d->len].klen = klen;
    d->entries[d->len].val = v;
    d->len++;
}

static void dict_set(DictObj* d, const char* ckey, Value v) {
    dict_set_n(d, ckey, (long long)strlen(ckey), v);
}

static int dict_del_n(DictObj* d, const char* key, long long klen) {
    for (long long i = 0; i < d->len; i++) {
        if (d->entries[i].klen == klen && memcmp(d->entries[i].key, key, (size_t)klen) == 0) {
            memmove(&d->entries[i], &d->entries[i + 1], sizeof(DictEntry) * (size_t)(d->len - i - 1));
            d->len--;
            return 1;
        }
    }
    return 0;
}

static char** eym_copy_params(char** params, long long n) {
    if (n == 0 || !params) return NULL;
    char** out = (char**)eym_xmalloc(sizeof(char*) * (size_t)n);
    for (long long i = 0; i < n; i++) out[i] = eym_strdup(params[i]);
    return out;
}

static DefaultFn* eym_copy_defs(DefaultFn* defs, long long ndefs) {
    if (ndefs == 0 || !defs) return NULL;
    DefaultFn* out = (DefaultFn*)eym_xmalloc(sizeof(DefaultFn) * (size_t)ndefs);
    for (long long i = 0; i < ndefs; i++) out[i] = defs[i];
    return out;
}

static FuncObj* func_new(const char* name, long long nparams, char** params,
                         DefaultFn* defs, long long ndefs, UserCode code,
                         Env* closure, InstObj* selfbind) {
    FuncObj* fn = (FuncObj*)eym_xmalloc(sizeof(FuncObj));
    fn->name = eym_strdup(name);
    fn->nparams = nparams;
    fn->params = eym_copy_params(params, nparams);
    fn->defs = eym_copy_defs(defs, ndefs);
    fn->ndefs = ndefs;
    fn->code = code;
    fn->closure = closure;
    fn->selfbind = selfbind;
    return fn;
}

static FuncObj* func_copy(const FuncObj* src) {
    FuncObj* fn = (FuncObj*)eym_xmalloc(sizeof(FuncObj));
    *fn = *src;
    return fn;
}

static Value v_func(FuncObj* fn) { Value v; v.tag = V_FUNC; v.u.fn = fn; return v; }

static ClassObj* class_new(const char* name) {
    ClassObj* c = (ClassObj*)eym_xmalloc(sizeof(ClassObj));
    c->name = eym_strdup(name);
    c->parent = NULL;
    c->mnames = NULL; c->methods = NULL; c->nmethods = 0; c->mcap = 0;
    c->classvars = dict_new();
    return c;
}

static Value v_class(ClassObj* c) { Value v; v.tag = V_CLASS; v.u.c = c; return v; }

static void class_add_method(ClassObj* c, const char* name, FuncObj* fn) {
    if (c->nmethods >= c->mcap) {
        c->mcap = c->mcap ? c->mcap * 2 : 8;
        c->mnames = (char**)eym_xrealloc(c->mnames, sizeof(char*) * (size_t)c->mcap);
        c->methods = (FuncObj**)eym_xrealloc(c->methods, sizeof(FuncObj*) * (size_t)c->mcap);
    }
    c->mnames[c->nmethods] = eym_strdup(name);
    c->methods[c->nmethods] = fn;
    c->nmethods++;
}

static FuncObj* class_find_method(ClassObj* c, const char* name) {
    for (ClassObj* k = c; k; k = k->parent) {
        for (long long i = 0; i < k->nmethods; i++) {
            if (strcmp(k->mnames[i], name) == 0) return k->methods[i];
        }
    }
    return NULL;
}

static int class_is_or_inherits(ClassObj* c, const char* name) {
    for (ClassObj* k = c; k; k = k->parent) {
        if (strcmp(k->name, name) == 0) return 1;
    }
    return 0;
}

static InstObj* inst_new(ClassObj* cls) {
    InstObj* inst = (InstObj*)eym_xmalloc(sizeof(InstObj));
    inst->cls = cls;
    inst->fields = dict_new();
    return inst;
}

static Value v_inst(InstObj* inst) { Value v; v.tag = V_INST; v.u.inst = inst; return v; }


struct Env {
    Env* parent;
    char** names; Value* vals; long long len, cap;
    char** gdecls; long long ng, ngcap;   
    char** ndecls; long long nn, nncap;  
};

static Env* eym_globals = NULL;

static Env* env_new(Env* parent) {
    Env* e = (Env*)eym_xmalloc(sizeof(Env));
    e->parent = parent;
    e->names = NULL; e->vals = NULL; e->len = 0; e->cap = 0;
    e->gdecls = NULL; e->ng = 0; e->ngcap = 0;
    e->ndecls = NULL; e->nn = 0; e->nncap = 0;
    return e;
}

static Value* env_lookup_local(Env* e, const char* name) {
    for (long long i = 0; i < e->len; i++) {
        if (strcmp(e->names[i], name) == 0) return &e->vals[i];
    }
    return NULL;
}

static Value* env_lookup(Env* e, const char* name) {
    for (Env* k = e; k; k = k->parent) {
        Value* p = env_lookup_local(k, name);
        if (p) return p;
    }
    return NULL;
}

static void env_define(Env* e, const char* name, Value v) {
    Value* p = env_lookup_local(e, name);
    if (p) { *p = v; return; }
    if (e->len >= e->cap) {
        e->cap = e->cap ? e->cap * 2 : 8;
        e->names = (char**)eym_xrealloc(e->names, sizeof(char*) * (size_t)e->cap);
        e->vals = (Value*)eym_xrealloc(e->vals, sizeof(Value) * (size_t)e->cap);
    }
    e->names[e->len] = eym_strdup(name);
    e->vals[e->len] = v;
    e->len++;
}

static int env_has_decl(char** list, long long n, const char* name) {
    for (long long i = 0; i < n; i++) {
        if (strcmp(list[i], name) == 0) return 1;
    }
    return 0;
}

static void env_declare(Env* e, const char* name, int global) {
    if (global) {
        if (!env_has_decl(e->gdecls, e->ng, name)) {
            if (e->ng >= e->ngcap) {
                e->ngcap = e->ngcap ? e->ngcap * 2 : 4;
                e->gdecls = (char**)eym_xrealloc(e->gdecls, sizeof(char*) * (size_t)e->ngcap);
            }
            e->gdecls[e->ng++] = eym_strdup(name);
        }
    } else {
        if (!env_has_decl(e->ndecls, e->nn, name)) {
            if (e->nn >= e->nncap) {
                e->nncap = e->nncap ? e->nncap * 2 : 4;
                e->ndecls = (char**)eym_xrealloc(e->ndecls, sizeof(char*) * (size_t)e->nncap);
            }
            e->ndecls[e->nn++] = eym_strdup(name);
        }
    }
}

static void env_assign(Env* e, const char* name, Value v, int line) {
    if (env_has_decl(e->gdecls, e->ng, name)) { env_define(eym_globals, name, v); return; }
    if (env_has_decl(e->ndecls, e->nn, name)) {
        for (Env* k = e->parent; k; k = k->parent) {
            Value* p = env_lookup_local(k, name);
            if (p) { *p = v; return; }
        }
        eym_name_error_nonlocal(name, line);
    }
    env_define(e, name, v);
}

static void env_del_name(Env* e, const char* name, int line) {
    for (Env* k = e; k; k = k->parent) {
        for (long long i = 0; i < k->len; i++) {
            if (strcmp(k->names[i], name) == 0) {
                memmove(&k->names[i], &k->names[i + 1], sizeof(char*) * (size_t)(k->len - i - 1));
                memmove(&k->vals[i], &k->vals[i + 1], sizeof(Value) * (size_t)(k->len - i - 1));
                k->len--;
                return;
            }
        }
    }
    eym_name_error(name, line);
}

#define SIG_THROW 1

typedef struct SigFrame {
    jmp_buf jb;
    struct SigFrame* prev;
} SigFrame;

static SigFrame* sig_top = NULL;
static int sig_code = 0;
static Value sig_payload;

static const char* eym_filename = "<program>";

static void eym_uncaught(int code, Value payload);

static void sig_raise(int code, Value payload) {
    sig_code = code;
    sig_payload = payload;
    if (!sig_top) eym_uncaught(code, payload);
    longjmp(sig_top->jb, 1);
}

static void eym_exit_msg(const char* msg) {
    fflush(stdout);
    fprintf(stderr, "%s: %s\n", eym_filename, msg);
    exit(1);
}

typedef struct ErrTypeEntry { char* name; ClassObj* cls; } ErrTypeEntry;
static ErrTypeEntry* err_types = NULL;
static long long n_err_types = 0, cap_err_types = 0;

static ClassObj* eym_err_type(const char* name) {
    for (long long i = 0; i < n_err_types; i++) {
        if (strcmp(err_types[i].name, name) == 0) return err_types[i].cls;
    }
    if (n_err_types >= cap_err_types) {
        cap_err_types = cap_err_types ? cap_err_types * 2 : 8;
        err_types = (ErrTypeEntry*)eym_xrealloc(err_types, sizeof(ErrTypeEntry) * (size_t)cap_err_types);
    }
    ClassObj* c = class_new(name);
    err_types[n_err_types].name = eym_strdup(name);
    err_types[n_err_types].cls = c;
    n_err_types++;
    return c;
}

static void eym_throw_error(const char* type, const char* msg, int line) {
    InstObj* inst = inst_new(eym_err_type(type));
    dict_set(inst->fields, "msg", v_str(msg));
    dict_set(inst->fields, "line", v_int(line));
    sig_raise(SIG_THROW, v_inst(inst));
}

static void eym_name_error(const char* name, int line) {
    char buf[256];
    snprintf(buf, sizeof(buf), "name '%s' is not defined", name);
    eym_throw_error("NameError", buf, line);
}

static void eym_name_error_nonlocal(const char* name, int line) {
    char buf[256];
    snprintf(buf, sizeof(buf), "no binding for nonlocal '%s'", name);
    eym_throw_error("NameError", buf, line);
}

static Value env_get(Env* e, const char* name, int line) {
    Value* p = env_lookup(e, name);
    if (!p) eym_name_error(name, line);
    return *p;
}

static void eym_uncaught(int code, Value payload) {
    if (code == SIG_THROW) {
        const char* type = "Error";
        const char* msg = "uncaught error";
        char* msg_owned = NULL;
        if (payload.tag == V_INST) {
            type = payload.u.inst->cls->name;
            Value* m = dict_get(payload.u.inst->fields, "msg");
            if (m) msg_owned = vtostr(m, 0);
        } else {
            msg_owned = vtostr(&payload, 0);
        }
        if (msg_owned) msg = msg_owned;
        fflush(stdout);
        fprintf(stderr, "%s: uncaught %s: %s\n", eym_filename, type, msg);
        exit(1);
    }
    fflush(stdout);
    fprintf(stderr, "%s: uncaught error\n", eym_filename);
    exit(1);
}

static void format_double(double d, SB* sb) {
    if (isnan(d)) { sb_adds(sb, "nan"); return; }
    if (isinf(d)) { sb_adds(sb, d > 0 ? "inf" : "-inf"); return; }
    char buf[64];
    snprintf(buf, sizeof(buf), "%g", d);
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strstr(buf, "inf") && !strstr(buf, "nan")) {
        strcat(buf, ".0");
    }
    sb_adds(sb, buf);
}

static const char* value_kind(const Value* v) {
    switch (v->tag) {
        case V_NULL: return "null";
        case V_BOOL: return "bool";
        case V_INT: return "int";
        case V_FLOAT: return "float";
        case V_STR: return "string";
        case V_LIST: return "list";
        case V_DICT: return "dict";
        case V_FUNC: return "function";
        case V_CLASS: return "class";
        case V_INST: return "instance";
        case V_NATIVE: return "function";
        case V_RANGE: return "range";
        default: return "unknown";
    }
}

static void vtostr_into(const Value* v, int repr, SB* sb) {
    switch (v->tag) {
        case V_NULL: sb_adds(sb, "null"); break;
        case V_BOOL: sb_adds(sb, v->u.b ? "yes" : "no"); break;
        case V_INT: {
            char buf[32];
            snprintf(buf, sizeof(buf), "%lld", v->u.i);
            sb_adds(sb, buf);
            break;
        }
        case V_FLOAT: format_double(v->u.f, sb); break;
        case V_STR: {
            StrObj* s = v->u.s;
            if (!repr) { sb_addn(sb, s->data, (size_t)s->len); break; }
            sb_addc(sb, '"');
            for (long long i = 0; i < s->len; i++) {
                char c = s->data[i];
                if (c == '"' || c == '\\') sb_addc(sb, '\\');
                sb_addc(sb, c);
            }
            sb_addc(sb, '"');
            break;
        }
        case V_LIST: {
            sb_addc(sb, '[');
            for (long long i = 0; i < v->u.l->len; i++) {
                if (i) sb_adds(sb, ", ");
                vtostr_into(&v->u.l->items[i], 1, sb);
            }
            sb_addc(sb, ']');
            break;
        }
        case V_DICT: {
            sb_addc(sb, '{');
            for (long long i = 0; i < v->u.d->len; i++) {
                if (i) sb_adds(sb, ", ");
                sb_addc(sb, '"');
                sb_addn(sb, v->u.d->entries[i].key, (size_t)v->u.d->entries[i].klen);
                sb_adds(sb, "\": ");
                vtostr_into(&v->u.d->entries[i].val, 1, sb);
            }
            sb_addc(sb, '}');
            break;
        }
        case V_FUNC: {
            sb_adds(sb, "<function ");
            sb_adds(sb, v->u.fn->name);
            sb_addc(sb, '>');
            break;
        }
        case V_CLASS: {
            sb_adds(sb, "<blueprint ");
            sb_adds(sb, v->u.c->name);
            sb_addc(sb, '>');
            break;
        }
        case V_INST: {
            sb_addc(sb, '<');
            sb_adds(sb, v->u.inst->cls->name);
            sb_adds(sb, " instance>");
            break;
        }
        case V_NATIVE: sb_adds(sb, "<native function>"); break;
        case V_RANGE: sb_adds(sb, "<range>"); break;
        default: sb_adds(sb, "?"); break;
    }
}

static char* vtostr(const Value* v, int repr) {
    SB sb;
    sb_init(&sb);
    vtostr_into(v, repr, &sb);
    if (!sb.data) return eym_strdup("");
    return sb.data;
}

static StrObj* eym_to_key(Value k) {
    SB sb;
    sb_init(&sb);
    vtostr_into(&k, 0, &sb);
    StrObj* s = str_new(sb.data ? sb.data : "", (long long)sb.len);
    free(sb.data);
    return s;
}

static int vtruthy(const Value* v) {
    switch (v->tag) {
        case V_NULL: return 0;
        case V_BOOL: return v->u.b;
        case V_INT: return v->u.i != 0;
        case V_FLOAT: return v->u.f != 0.0;
        case V_STR: return v->u.s->len != 0;
        case V_LIST: return v->u.l->len != 0;
        case V_DICT: return v->u.d->len != 0;
        default: return 1;
    }
}

static int vtruthy_v(Value v) { return vtruthy(&v); }

static int is_numeric(const Value* v) { return v->tag == V_INT || v->tag == V_FLOAT; }

static double to_double(const Value* v) {
    return v->tag == V_INT ? (double)v->u.i : v->u.f;
}

static int vequal(const Value* a, const Value* b) {
    if (is_numeric(a) && is_numeric(b)) {
        if (a->tag == V_INT && b->tag == V_INT) return a->u.i == b->u.i;
        return to_double(a) == to_double(b);
    }
    if (a->tag != b->tag) return 0;
    switch (a->tag) {
        case V_NULL: return 1;
        case V_BOOL: return a->u.b == b->u.b;
        case V_STR: {
            StrObj* x = a->u.s; StrObj* y = b->u.s;
            return x->len == y->len && memcmp(x->data, y->data, (size_t)x->len) == 0;
        }
        case V_LIST: {
            ListObj* x = a->u.l; ListObj* y = b->u.l;
            if (x->len != y->len) return 0;
            for (long long i = 0; i < x->len; i++) {
                if (!vequal(&x->items[i], &y->items[i])) return 0;
            }
            return 1;
        }
        case V_DICT: {
            DictObj* x = a->u.d; DictObj* y = b->u.d;
            if (x->len != y->len) return 0;
            for (long long i = 0; i < x->len; i++) {
                Value* other = dict_get_n(y, x->entries[i].key, x->entries[i].klen);
                if (!other || !vequal(&x->entries[i].val, other)) return 0;
            }
            return 1;
        }
        default: return 0; 
    }
}

static int videntical(const Value* a, const Value* b) {
    if (a->tag != b->tag) return 0;
    switch (a->tag) {
        case V_LIST: return a->u.l == b->u.l;
        case V_DICT: return a->u.d == b->u.d;
        case V_FUNC: return a->u.fn == b->u.fn;
        case V_CLASS: return a->u.c == b->u.c;
        case V_INST: return a->u.inst == b->u.inst;
        default: return vequal(a, b); 
    }
}


enum {
    EYM_ADD, EYM_SUB, EYM_MUL, EYM_DIV, EYM_FLOORDIV, EYM_MOD, EYM_POW,
    EYM_LT, EYM_LE, EYM_GT, EYM_GE, EYM_EQ, EYM_NE, EYM_WITHIN, EYM_SAME
};

static const char* eym_op_text(int op) {
    switch (op) {
        case EYM_ADD: return "+";
        case EYM_SUB: return "-";
        case EYM_MUL: return "*";
        case EYM_DIV: return "/";
        case EYM_FLOORDIV: return "//";
        case EYM_MOD: return "%";
        case EYM_POW: return "**";
        case EYM_LT: return "<";
        case EYM_LE: return "<=";
        case EYM_GT: return ">";
        case EYM_GE: return ">=";
        case EYM_EQ: return "==";
        case EYM_NE: return "!=";
        case EYM_WITHIN: return "within";
        case EYM_SAME: return "same";
        default: return "?";
    }
}

static void eym_type_mismatch2(int op, const Value* l, const Value* r, int line) {
    char buf[192];
    snprintf(buf, sizeof(buf), "unsupported operand types for '%s': %s and %s",
             eym_op_text(op), value_kind(l), value_kind(r));
    eym_throw_error("TypeMismatchError", buf, line);
}

Value eym_bin(int op, Value l, Value r, int line) {
    switch (op) {
        case EYM_EQ: return v_bool(vequal(&l, &r));
        case EYM_NE: return v_bool(!vequal(&l, &r));
        case EYM_SAME: return v_bool(videntical(&l, &r));
        case EYM_WITHIN: {
            if (r.tag == V_LIST) {
                ListObj* list = r.u.l;
                for (long long i = 0; i < list->len; i++) {
                    if (vequal(&list->items[i], &l)) return v_bool(1);
                }
                return v_bool(0);
            }
            if (r.tag == V_DICT) {
                StrObj* key = eym_to_key(l);
                Value* found = dict_get_n(r.u.d, key->data, key->len);
                int ok = found != NULL;
                free(key);
                return v_bool(ok);
            }
            if (r.tag == V_STR && l.tag == V_STR) {
                StrObj* hay = r.u.s; StrObj* needle = l.u.s;
                int found = 0;
                if (needle->len == 0) found = 1;
                else if (hay->len >= needle->len) {
                    for (long long i = 0; i + needle->len <= hay->len && !found; i++) {
                        if (memcmp(hay->data + i, needle->data, (size_t)needle->len) == 0) found = 1;
                    }
                }
                return v_bool(found);
            }
            char buf[128];
            snprintf(buf, sizeof(buf), "cannot test membership in a %s", value_kind(&r));
            eym_throw_error("TypeMismatchError", buf, line);
        }
        default: break;
    }

    if (op == EYM_ADD && (l.tag == V_STR || r.tag == V_STR)) {
        SB sb;
        sb_init(&sb);
        vtostr_into(&l, 0, &sb);
                vtostr_into(&l, 0, &sb);
        vtostr_into(&r, 0, &sb);
        Value out = sb.data ? v_str_n(sb.data, (long long)sb.len) : v_str("");
        free(sb.data);
        return out;
    }
    if (op == EYM_ADD && l.tag == V_LIST && r.tag == V_LIST) {
        ListObj* out = list_new();
        for (long long i = 0; i < l.u.l->len; i++) list_push(out, l.u.l->items[i]);
        for (long long i = 0; i < r.u.l->len; i++) list_push(out, r.u.l->items[i]);
        return v_list(out);
    }

    if (!is_numeric(&l) || !is_numeric(&r)) {
        if (op == EYM_LT || op == EYM_LE || op == EYM_GT || op == EYM_GE) {
            if (l.tag == V_STR && r.tag == V_STR) {
                StrObj* a = l.u.s; StrObj* b = r.u.s;
                long long minlen = a->len < b->len ? a->len : b->len;
                int cmp = memcmp(a->data, b->data, (size_t)minlen);
                if (cmp == 0) cmp = (a->len > minlen) - (b->len > minlen);
                switch (op) {
                    case EYM_LT: return v_bool(cmp < 0);
                    case EYM_LE: return v_bool(cmp <= 0);
                    case EYM_GT: return v_bool(cmp > 0);
                    default: return v_bool(cmp >= 0);
                }
            }
        }
        eym_type_mismatch2(op, &l, &r, line);
    }

    int both_int = l.tag == V_INT && r.tag == V_INT;
    switch (op) {
        case EYM_DIV: {
            double rv = to_double(&r);
            if (rv == 0.0) eym_throw_error("DivisionError", "division by zero", line);
            return v_float(to_double(&l) / rv);
        }
        case EYM_FLOORDIV: {
            if (both_int) {
                long long b = r.u.i;
                if (b == 0) eym_throw_error("DivisionError", "division by zero", line);
                long long a = l.u.i;
                long long q = a / b;
                if ((a % b != 0) && ((a < 0) != (b < 0))) q--; 
                return v_int(q);
            }
            double b = to_double(&r);
            if (b == 0.0) eym_throw_error("DivisionError", "division by zero", line);
            return v_float(floor(to_double(&l) / b));
        }
        case EYM_MOD: {
            if (both_int) {
                long long b = r.u.i;
                if (b == 0) eym_throw_error("DivisionError", "modulo by zero", line);
                long long a = l.u.i;
                long long m = a % b;
                if (m != 0 && ((m < 0) != (b < 0))) m += b; 
                return v_int(m);
            }
            double b = to_double(&r);
            double m = fmod(to_double(&l), b);
            if (m != 0.0 && ((m < 0) != (b < 0))) m += b;
            return v_float(m);
        }
        case EYM_POW: {
            if (both_int && r.u.i >= 0) {
                long long base = l.u.i, exp = r.u.i, res = 1;
                for (long long i = 0; i < exp; i++) res *= base;
                return v_int(res);
            }
            return v_float(pow(to_double(&l), to_double(&r)));
        }
        case EYM_ADD: return both_int ? v_int(l.u.i + r.u.i) : v_float(to_double(&l) + to_double(&r));
        case EYM_SUB: return both_int ? v_int(l.u.i - r.u.i) : v_float(to_double(&l) - to_double(&r));
        case EYM_MUL: return both_int ? v_int(l.u.i * r.u.i) : v_float(to_double(&l) * to_double(&r));
        case EYM_LT: return both_int ? v_bool(l.u.i < r.u.i) : v_bool(to_double(&l) < to_double(&r));
        case EYM_LE: return both_int ? v_bool(l.u.i <= r.u.i) : v_bool(to_double(&l) <= to_double(&r));
        case EYM_GT: return both_int ? v_bool(l.u.i > r.u.i) : v_bool(to_double(&l) > to_double(&r));
        case EYM_GE: return both_int ? v_bool(l.u.i >= r.u.i) : v_bool(to_double(&l) >= to_double(&r));
        default: break;
    }
    fprintf(stderr, "eymc runtime: internal error: unhandled operator %d\n", op);
    exit(1);
}

Value eym_get_attr(Value obj, const char* name, int line) {
    if (obj.tag == V_INST) {
        InstObj* inst = obj.u.inst;
        Value* f = dict_get(inst->fields, name);
        if (f) return *f;
        FuncObj* m = class_find_method(inst->cls, name);
        if (m) {
            FuncObj* bound = func_copy(m);
            bound->selfbind = inst;
            return v_func(bound);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "'%s' has no attribute '%s'", inst->cls->name, name);
        eym_throw_error("AttributeError", buf, line);
    }
    if (obj.tag == V_CLASS) {
        ClassObj* cls = obj.u.c;
        Value* v = dict_get(cls->classvars, name);
        if (v) return *v;
        FuncObj* m = class_find_method(cls, name);
        if (m) return v_func(func_copy(m));
        char buf[256];
        snprintf(buf, sizeof(buf), "class '%s' has no attribute '%s'", cls->name, name);
        eym_throw_error("AttributeError", buf, line);
    }
    char buf[192];
    snprintf(buf, sizeof(buf), "cannot access attribute '%s' on a %s", name, value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
    return v_null();
}

void eym_set_attr(Value obj, const char* name, Value val, int line) {
    if (obj.tag == V_INST) {
        dict_set(obj.u.inst->fields, name, val);
        return;
    }
    char buf[192];
    snprintf(buf, sizeof(buf), "cannot set attribute '%s' on a %s", name, value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
}

static long long as_index(Value v, int line) {
    if (v.tag == V_INT) return v.u.i;
    char buf[128];
    snprintf(buf, sizeof(buf), "index must be an int, got %s", value_kind(&v));
    eym_throw_error("TypeMismatchError", buf, line);
    return 0;
}

Value eym_index_get(Value obj, Value idx, int line) {
    if (obj.tag == V_LIST) {
        ListObj* l = obj.u.l;
        long long i = as_index(idx, line);
        if (i < 0) i += l->len;
        if (i < 0 || i >= l->len) eym_throw_error("IndexError", "list index out of range", line);
        return l->items[i];
    }
    if (obj.tag == V_DICT) {
        DictObj* d = obj.u.d;
        StrObj* k = eym_to_key(idx);
        Value* it = dict_get_n(d, k->data, k->len);
        if (!it) {
            char buf[256];
            snprintf(buf, sizeof(buf), "key '%s' not found", k->data);
            free(k);
            eym_throw_error("KeyError", buf, line);
        }
        Value out = *it;
        free(k);
        return out;
    }
    if (obj.tag == V_STR) {
        StrObj* s = obj.u.s;
        long long i = as_index(idx, line);
        if (i < 0) i += s->len;
        if (i < 0 || i >= s->len) eym_throw_error("IndexError", "string index out of range", line);
        return v_str_n(s->data + i, 1);
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot index into a %s", value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
    return v_null();
}

void eym_index_set(Value obj, Value idx, Value val, int line) {
    if (obj.tag == V_LIST) {
        ListObj* l = obj.u.l;
        long long i = as_index(idx, line);
        if (i < 0) i += l->len;
        if (i < 0 || i >= l->len) eym_throw_error("IndexError", "list index out of range", line);
        l->items[i] = val;
        return;
    }
    if (obj.tag == V_DICT) {
        StrObj* k = eym_to_key(idx);
        dict_set_n(obj.u.d, k->data, k->len, val);
        free(k);
        return;
    }
    if (obj.tag == V_STR) eym_throw_error("TypeMismatchError", "strings are immutable", line);
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot assign into a %s", value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
}


static void eym_materialize(Value v, Value** out_items, long long* out_n, int line) {
    if (v.tag == V_LIST) {
        ListObj* l = v.u.l;
        Value* items = (Value*)eym_xmalloc(sizeof(Value) * (size_t)(l->len ? l->len : 1));
        memcpy(items, l->items, sizeof(Value) * (size_t)l->len);
        *out_items = items;
        *out_n = l->len;
        return;
    }
    if (v.tag == V_DICT) {
        DictObj* d = v.u.d;
        Value* items = (Value*)eym_xmalloc(sizeof(Value) * (size_t)(d->len ? d->len : 1));
        for (long long i = 0; i < d->len; i++) {
            items[i] = v_str_n(d->entries[i].key, d->entries[i].klen);
        }
        *out_items = items;
        *out_n = d->len;
        return;
    }
    if (v.tag == V_STR) {
        StrObj* s = v.u.s;
        Value* items = (Value*)eym_xmalloc(sizeof(Value) * (size_t)(s->len ? s->len : 1));
        for (long long i = 0; i < s->len; i++) items[i] = v_str_n(s->data + i, 1);
        *out_items = items;
        *out_n = s->len;
        return;
    }
    if (v.tag == V_RANGE) {
        RangeObj r = v.u.r;
        long long n = 0;
        if (r.step > 0) {
            for (long long i = r.start; i < r.stop; i += r.step) n++;
        } else if (r.step < 0) {
            for (long long i = r.start; i > r.stop; i += r.step) n++;
        }
        Value* items = (Value*)eym_xmalloc(sizeof(Value) * (size_t)(n ? n : 1));
        long long k = 0;
        if (r.step > 0) {
            for (long long i = r.start; i < r.stop; i += r.step) items[k++] = v_int(i);
        } else if (r.step < 0) {
            for (long long i = r.start; i > r.stop; i += r.step) items[k++] = v_int(i);
        }
        *out_items = items;
        *out_n = n;
        return;
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot loop over a %s", value_kind(&v));
    eym_throw_error("TypeMismatchError", buf, line);
}


static Value eym_call_func(FuncObj* fn, Value* args, int n) {
    Env* call_env = env_new(fn->closure);
    long long pi = 0;
    if (fn->selfbind) {
        if (fn->nparams == 0) {
            char buf[192];
            snprintf(buf, sizeof(buf), "method '%s' declares no 'self' parameter", fn->name);
            eym_throw_error("ArgumentError", buf, 0);
        }
        env_define(call_env, fn->params[0], v_inst(fn->selfbind));
        pi = 1;
    }
    long long provided = n;
    long long max_params = fn->nparams - pi;
    if (provided > max_params) {
        char buf[192];
        snprintf(buf, sizeof(buf), "too many arguments to '%s' (expected at most %lld, got %lld)",
                 fn->name, max_params, provided);
        eym_throw_error("ArgumentError", buf, 0);
    }
    for (long long i = pi; i < fn->nparams; i++) {
        long long argi = i - pi;
        if (argi < provided) {
            env_define(call_env, fn->params[i], args[argi]);
        } else if (i < fn->ndefs && fn->defs && fn->defs[i]) {
            env_define(call_env, fn->params[i], fn->defs[i](call_env));
        } else {
            char buf[192];
            snprintf(buf, sizeof(buf), "missing required argument '%s' in call to '%s'",
                     fn->params[i], fn->name);
            eym_throw_error("ArgumentError", buf, 0);
        }
    }
    return fn->code(call_env);
}

static Value eym_call(Value callee, Value* args, int n, int line) {
    if (callee.tag == V_FUNC) return eym_call_func(callee.u.fn, args, n);
    if (callee.tag == V_NATIVE) return callee.u.nat(args, n);
    if (callee.tag == V_CLASS) {
        ClassObj* cls = callee.u.c;
        InstObj* inst = inst_new(cls);
        FuncObj* init = class_find_method(cls, "init");
        if (init) {
            FuncObj* bound = func_copy(init);
            bound->selfbind = inst;
            eym_call_func(bound, args, n);
        }
        return v_inst(inst);
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "a %s is not callable", value_kind(&callee));
    eym_throw_error("TypeMismatchError", buf, line);
    return v_null();
}

static Value eym_call_attr(Value obj, const char* name, Value* args, int n, int line) {
    if (obj.tag == V_INST) {
        InstObj* inst = obj.u.inst;
        Value* f = dict_get(inst->fields, name);
        if (f) return eym_call(*f, args, n, line);
        FuncObj* m = class_find_method(inst->cls, name);
        if (m) {
            FuncObj* bound = func_copy(m);
            bound->selfbind = inst;
            return eym_call_func(bound, args, n);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "'%s' has no attribute '%s'", inst->cls->name, name);
        eym_throw_error("AttributeError", buf, line);
    }
    if (obj.tag == V_CLASS) {
        ClassObj* cls = obj.u.c;
        Value* v = dict_get(cls->classvars, name);
        if (v) return eym_call(*v, args, n, line);
        FuncObj* m = class_find_method(cls, name);
        if (m) return eym_call_func(m, args, n);
        char buf[256];
        snprintf(buf, sizeof(buf), "class '%s' has no attribute '%s'", cls->name, name);
        eym_throw_error("AttributeError", buf, line);
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "cannot call an attribute on a %s", value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
    return v_null();
}


static char** loaded_modules = NULL;
static long long n_loaded = 0, cap_loaded = 0;

static int eym_module_loaded(const char* name) {
    for (long long i = 0; i < n_loaded; i++) {
        if (strcmp(loaded_modules[i], name) == 0) return 1;
    }
    return 0;
}

static void eym_mark_module(const char* name) {
    if (n_loaded >= cap_loaded) {
        cap_loaded = cap_loaded ? cap_loaded * 2 : 4;
        loaded_modules = (char**)eym_xrealloc(loaded_modules, sizeof(char*) * (size_t)cap_loaded);
    }
    loaded_modules[n_loaded++] = eym_strdup(name);
}

static double num_arg(Value* args, int n, int i, const char* fname, int line) {
    if (i >= n) eym_throw_error("ArgumentError", fname, line);
    if (args[i].tag == V_INT) return (double)args[i].u.i;
    if (args[i].tag == V_FLOAT) return args[i].u.f;
    char buf[160];
    snprintf(buf, sizeof(buf), "%s: expected a number", fname);
    eym_throw_error("TypeMismatchError", buf, line);
    return 0.0;
}

static Value bi_out(Value* args, int n) {
    for (int i = 0; i < n; i++) {
        if (i) printf(" ");
        char* s = vtostr(&args[i], 0);
        fputs(s, stdout);
        free(s);
    }
    printf("\n");
    return v_null();
}

static Value bi_getuser(Value* args, int n) {
    if (n > 0) {
        char* s = vtostr(&args[0], 0);
        fputs(s, stdout);
        free(s);
        fflush(stdout);
    }
    char* line = NULL;
    size_t cap = 0;
    ssize_t got = getline(&line, &cap, stdin);
    if (got < 0) {
        free(line);
        sig_raise(SIG_THROW, v_null()); 
    }
    if (got > 0 && line[got - 1] == '\n') line[got - 1] = 0;
    Value out = v_str(line);
    free(line);
    return out;
}

static Value bi_cmd(Value* args, int n) {
    if (n == 0 || args[0].tag != V_STR) {
        eym_throw_error("ArgumentError", "cmd(command) expects a string", 0);
    }
    StrObj* s = args[0].u.s;
    char* cmd = eym_strdup_n(s->data, s->len);
    int rc = system(cmd);
    free(cmd);
    return v_int(rc);
}

static Value bi_sizeof(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "sizeof(x) needs an argument", 0);
    Value* a = &args[0];
    if (a->tag == V_STR) return v_int(a->u.s->len);
    if (a->tag == V_LIST) return v_int(a->u.l->len);
    if (a->tag == V_DICT) return v_int(a->u.d->len);
    char buf[128];
    snprintf(buf, sizeof(buf), "sizeof() doesn't apply to a %s", value_kind(a));
    eym_throw_error("TypeMismatchError", buf, 0);
    return v_null();
}

static Value bi_kind(Value* args, int n) {
    return v_str(n == 0 ? "null" : value_kind(&args[0]));
}

static Value bi_grab(Value* args, int n) {
    if (n < 2) eym_throw_error("ArgumentError", "grab(obj, name) needs 2 arguments", 0);
    char* name = vtostr(&args[1], 0);
    SigFrame f;
    f.prev = sig_top;
    sig_top = &f;
    volatile int have_result = 0;
    Value out = v_null();
    if (setjmp(f.jb) == 0) {
        out = eym_get_attr(args[0], name, 0);
        have_result = 1;
    }
    free(name);
    sig_top = f.prev;
    if (have_result) return out;
    if (n >= 3) return args[2];
    sig_raise(sig_code, sig_payload);
    return v_null();
}

static Value bi_put(Value* args, int n) {
    if (n < 3) eym_throw_error("ArgumentError", "put(obj, name, value) needs 3 arguments", 0);
    char* name = vtostr(&args[1], 0);
    eym_set_attr(args[0], name, args[2], 0);
    free(name);
    return v_null();
}

static Value bi_has(Value* args, int n) {
    if (n < 2) eym_throw_error("ArgumentError", "has(obj, name) needs 2 arguments", 0);
    char* name = vtostr(&args[1], 0);
    SigFrame f;
    f.prev = sig_top;
    sig_top = &f;
    volatile int ok = 0;
    if (setjmp(f.jb) == 0) {
        eym_get_attr(args[0], name, 0);
        ok = 1;
    }
    free(name);
    sig_top = f.prev;
    return v_bool(ok);
}

static Value bi_nums(Value* args, int n) {
    long long start = 0, stop = 0, step = 1;
    for (int i = 0; i < n; i++) {
        if (args[i].tag != V_INT) {
            eym_throw_error("ArgumentError", "nums() arguments must be ints", 0);
        }
    }
    if (n == 1) stop = args[0].u.i;
    else if (n == 2) { start = args[0].u.i; stop = args[1].u.i; }
    else if (n >= 3) { start = args[0].u.i; stop = args[1].u.i; step = args[2].u.i; }
    else eym_throw_error("ArgumentError", "nums() needs 1 to 3 arguments", 0);
    if (step == 0) eym_throw_error("ArgumentError", "nums() step cannot be zero", 0);
    return v_range(start, stop, step);
}

static Value bi_append(Value* args, int n) {
    if (n < 2 || args[0].tag != V_LIST) {
        eym_throw_error("ArgumentError", "append(list, value) expects a list", 0);
    }
    list_push(args[0].u.l, args[1]);
    return v_null();
}

static Value bi_pop(Value* args, int n) {
    (void)n;
    if (args[0].tag != V_LIST) eym_throw_error("ArgumentError", "pop(list) expects a list", 0);
    ListObj* l = args[0].u.l;
    if (l->len == 0) eym_throw_error("IndexError", "pop from an empty list", 0);
    Value v = l->items[l->len - 1];
    l->len--;
    return v;
}

static Value bi_keys(Value* args, int n) {
    (void)n;
    if (args[0].tag != V_DICT) eym_throw_error("ArgumentError", "keys(dict) expects a dict", 0);
    DictObj* d = args[0].u.d;
    ListObj* out = list_new();
    for (long long i = 0; i < d->len; i++) {
        list_push(out, v_str_n(d->entries[i].key, d->entries[i].klen));
    }
    return v_list(out);
}

static Value bi_values(Value* args, int n) {
    (void)n;
    if (args[0].tag != V_DICT) eym_throw_error("ArgumentError", "values(dict) expects a dict", 0);
    DictObj* d = args[0].u.d;
    ListObj* out = list_new();
    for (long long i = 0; i < d->len; i++) list_push(out, d->entries[i].val);
    return v_list(out);
}

static Value bi_joinstr(Value* args, int n) {
    if (n < 2 || args[0].tag != V_STR || args[1].tag != V_LIST) {
        eym_throw_error("ArgumentError", "joinstr(sep, list) expects a string and a list", 0);
    }
    StrObj* sep = args[0].u.s;
    ListObj* l = args[1].u.l;
    SB sb;
    sb_init(&sb);
    for (long long i = 0; i < l->len; i++) {
        if (i) sb_addn(&sb, sep->data, (size_t)sep->len);
        char* s = vtostr(&l->items[i], 0);
        sb_adds(&sb, s);
        free(s);
    }
    Value out = sb.data ? v_str_n(sb.data, (long long)sb.len) : v_str("");
    free(sb.data);
    return out;
}

static Value bi_splitstr(Value* args, int n) {
    if (n < 2 || args[0].tag != V_STR || args[1].tag != V_STR) {
        eym_throw_error("ArgumentError", "splitstr(string, sep) expects two strings", 0);
    }
    StrObj* s = args[0].u.s;
    StrObj* sep = args[1].u.s;
    ListObj* out = list_new();
    if (sep->len == 0) {
        list_push(out, v_str_n(s->data, s->len));
        return v_list(out);
    }
    long long pos = 0;
    while (1) {
        long long found = -1;
        for (long long i = pos; i + sep->len <= s->len; i++) {
            if (memcmp(s->data + i, sep->data, (size_t)sep->len) == 0) { found = i; break; }
        }
        if (found < 0) break;
        list_push(out, v_str_n(s->data + pos, found - pos));
        pos = found + sep->len;
    }
    list_push(out, v_str_n(s->data + pos, s->len - pos));
    return v_list(out);
}

static Value bi_sqrt(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "sqrt(x) needs an argument", 0);
    return v_float(sqrt(num_arg(args, n, 0, "sqrt", 0)));
}

static Value bi_floor(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "floor(x) needs an argument", 0);
    return v_int((long long)floor(num_arg(args, n, 0, "floor", 0)));
}

static Value bi_ceil(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "ceil(x) needs an argument", 0);
    return v_int((long long)ceil(num_arg(args, n, 0, "ceil", 0)));
}

static Value bi_absval(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "absval(x) needs an argument", 0);
    Value* a = &args[0];
    if (a->tag == V_INT) return v_int(a->u.i < 0 ? -a->u.i : a->u.i);
    return v_float(fabs(num_arg(args, n, 0, "absval", 0)));
}

static Value bi_roundval(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "roundval(x) needs an argument", 0);
    return v_int((long long)llround(num_arg(args, n, 0, "roundval", 0)));
}

static Value bi_intval(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "intval(x) needs an argument", 0);
    Value* a = &args[0];
    if (a->tag == V_INT) return *a;
    if (a->tag == V_FLOAT) return v_int((long long)a->u.f);
    if (a->tag == V_BOOL) return v_int(a->u.b ? 1 : 0);
    if (a->tag == V_STR) {
        char* s = eym_strdup_n(a->u.s->data, a->u.s->len);
        const char* p = s;
        while (isspace((unsigned char)*p)) p++;
        char* end = NULL;
        errno = 0;
        long long v = strtoll(p, &end, 10);
        if (end == p) {
            char buf[192];
            snprintf(buf, sizeof(buf), "cannot convert '%s' to an int", s);
            free(s);
            eym_throw_error("ValueError", buf, 0);
        }
        free(s);
        return v_int(v);
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot convert a %s to an int", value_kind(a));
    eym_throw_error("TypeMismatchError", buf, 0);
    return v_null();
}

static Value bi_floatval(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "floatval(x) needs an argument", 0);
    Value* a = &args[0];
    if (a->tag == V_FLOAT) return *a;
    if (a->tag == V_INT) return v_float((double)a->u.i);
    if (a->tag == V_STR) {
        char* s = eym_strdup_n(a->u.s->data, a->u.s->len);
        const char* p = s;
        while (isspace((unsigned char)*p)) p++;
        char* end = NULL;
        errno = 0;
        double v = strtod(p, &end);
        if (end == p) {
            char buf[192];
            snprintf(buf, sizeof(buf), "cannot convert '%s' to a float", s);
            free(s);
            eym_throw_error("ValueError", buf, 0);
        }
        free(s);
        return v_float(v);
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot convert a %s to a float", value_kind(a));
    eym_throw_error("TypeMismatchError", buf, 0);
    return v_null();
}

static Value bi_strval(Value* args, int n) {
    if (n == 0) return v_str("null");
    char* s = vtostr(&args[0], 0);
    Value out = v_str(s);
    free(s);
    return out;
}

static Value bi_classname(Value* args, int n) {
    if (n == 0) eym_throw_error("ArgumentError", "classname(x) needs an argument", 0);
    if (args[0].tag == V_INST) return v_str(args[0].u.inst->cls->name);
    if (args[0].tag == V_CLASS) return v_str(args[0].u.c->name);
    eym_throw_error("TypeMismatchError", "classname() expects an instance or blueprint", 0);
    return v_null();
}

static void register_builtins(Env* globals) {
    struct { const char* name; NativeFn fn; } table[] = {
        {"out", bi_out}, {"getuser", bi_getuser}, {"cmd", bi_cmd},
        {"sizeof", bi_sizeof}, {"kind", bi_kind}, {"grab", bi_grab},
        {"put", bi_put}, {"has", bi_has}, {"nums", bi_nums},
        {"append", bi_append}, {"pop", bi_pop}, {"keys", bi_keys},
        {"values", bi_values}, {"joinstr", bi_joinstr}, {"splitstr", bi_splitstr},
        {"sqrt", bi_sqrt}, {"floor", bi_floor}, {"ceil", bi_ceil},
        {"absval", bi_absval}, {"roundval", bi_roundval}, {"intval", bi_intval},
        {"floatval", bi_floatval}, {"strval", bi_strval}, {"classname", bi_classname},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        env_define(globals, table[i].name, v_native(table[i].fn));
    }
}

static int eym_catch_matches(Value payload, const char* type_or_null) {
    if (!type_or_null) return 1;
    if (payload.tag == V_INST) return class_is_or_inherits(payload.u.inst->cls, type_or_null);
    return strcmp(value_kind(&payload), type_or_null) == 0;
}

Value eym_neg(Value v, int line) {
    if (v.tag == V_INT) return v_int(-v.u.i);
    if (v.tag == V_FLOAT) return v_float(-v.u.f);
    char buf[128];
    snprintf(buf, sizeof(buf), "cannot negate a %s", value_kind(&v));
    eym_throw_error("TypeMismatchError", buf, line);
    return v_null();
}

void eym_del_index(Value obj, Value idx, int line) {
    if (obj.tag == V_LIST) {
        ListObj* l = obj.u.l;
        long long i = as_index(idx, line);
        if (i < 0) i += l->len;
        if (i < 0 || i >= l->len) eym_throw_error("IndexError", "list index out of range", line);
        memmove(&l->items[i], &l->items[i + 1], sizeof(Value) * (size_t)(l->len - i - 1));
        l->len--;
        return;
    }
    if (obj.tag == V_DICT) {
        DictObj* d = obj.u.d;
        StrObj* k = eym_to_key(idx);
        int ok = dict_del_n(d, k->data, k->len);
        if (!ok) {
            char buf[256];
            snprintf(buf, sizeof(buf), "key '%s' not found", k->data);
            free(k);
            eym_throw_error("KeyError", buf, line);
        }
        free(k);
        return;
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "cannot remove an index from a %s", value_kind(&obj));
    eym_throw_error("TypeMismatchError", buf, line);
}

void eym_del_attr(Value obj, const char* name, int line) {
    if (obj.tag == V_INST) {
        if (!dict_del_n(obj.u.inst->fields, name, (long long)strlen(name))) {
            char buf[192];
            snprintf(buf, sizeof(buf), "no attribute '%s' to remove", name);
            eym_throw_error("AttributeError", buf, line);
        }
        return;
    }
    eym_throw_error("SyntaxError", "invalid 'remove' target", line);
}

void eym_program(Env* env);

int main(void) {
    eym_globals = env_new(NULL);
    register_builtins(eym_globals);
    eym_program(eym_globals);
    return 0;
}
