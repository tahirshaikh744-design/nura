#include "nura.h"

static void print_indent(FILE *out, int indent) {
    int i;
    for (i = 0; i < indent; i++) {
        fputs("  ", out);
    }
}

static const char *safe_str(const char *s) {
    return (s != NULL) ? s : "<null>";
}

static void print_escaped_string(FILE *out, const char *data, size_t len) {
    size_t i;

    fputc('"', out);
    if (data != NULL) {
        for (i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)data[i];
            switch (ch) {
                case '\n':
                    fputs("\\n", out);
                    break;
                case '\t':
                    fputs("\\t", out);
                    break;
                case '\r':
                    fputs("\\r", out);
                    break;
                case '"':
                    fputs("\\\"", out);
                    break;
                case '\\':
                    fputs("\\\\", out);
                    break;
                case '\0':
                    fputs("\\0", out);
                    break;
                default:
                    if (ch < 0x20u || ch == 0x7Fu) {
                        fprintf(out, "\\x%02x", (unsigned int)ch);
                    } else {
                        fputc((int)ch, out);
                    }
                    break;
            }
        }
    }
    fputc('"', out);
}

static void print_escaped_char(FILE *out, uint64_t val) {
    unsigned char ch = (unsigned char)(val & 0xFFu);

    fputc('\'', out);
    switch (ch) {
        case '\n':
            fputs("\\n", out);
            break;
        case '\t':
            fputs("\\t", out);
            break;
        case '\r':
            fputs("\\r", out);
            break;
        case '\'':
            fputs("\\'", out);
            break;
        case '\\':
            fputs("\\\\", out);
            break;
        case '\0':
            fputs("\\0", out);
            break;
        default:
            if (ch < 0x20u || ch >= 0x7Fu) {
                fprintf(out, "\\x%02x", (unsigned int)ch);
            } else {
                fputc((int)ch, out);
            }
            break;
    }
    fputc('\'', out);
}

static const char *prim_type_name(PrimitiveType prim) {
    switch (prim) {
        case PRIM_VOID:  return "void";
        case PRIM_BOOL:  return "bool";
        case PRIM_U8:    return "u8";
        case PRIM_I32:   return "i32";
        case PRIM_I64:   return "i64";
        case PRIM_U32:   return "u32";
        case PRIM_U64:   return "u64";
        case PRIM_F32:   return "f32";
        case PRIM_F64:   return "f64";
        case PRIM_STR:   return "str";
        case PRIM_ARENA: return "Arena";
    }
    return "<unknown-prim>";
}

static const char *unary_op_name(UnaryOp op) {
    switch (op) {
        case UNOP_NEG:    return "-";
        case UNOP_NOT:    return "!";
        case UNOP_BITNOT: return "~";
        case UNOP_ADDR:   return "&";
        case UNOP_DEREF:  return "*";
    }
    return "<unknown-unop>";
}

static const char *binary_op_name(BinaryOp op) {
    switch (op) {
        case BINOP_MUL:    return "*";
        case BINOP_DIV:    return "/";
        case BINOP_MOD:    return "%";
        case BINOP_ADD:    return "+";
        case BINOP_SUB:    return "-";
        case BINOP_SHL:    return "<<";
        case BINOP_SHR:    return ">>";
        case BINOP_LT:     return "<";
        case BINOP_LE:     return "<=";
        case BINOP_GT:     return ">";
        case BINOP_GE:     return ">=";
        case BINOP_EQ:     return "==";
        case BINOP_NEQ:    return "!=";
        case BINOP_BITAND: return "&";
        case BINOP_BITXOR: return "^";
        case BINOP_BITOR:  return "|";
        case BINOP_AND:    return "&&";
        case BINOP_OR:     return "||";
    }
    return "<unknown-binop>";
}

static const char *assign_op_name(AssignOp op) {
    switch (op) {
        case ASSIGN_EQ:  return "=";
        case ASSIGN_ADD: return "+=";
        case ASSIGN_SUB: return "-=";
        case ASSIGN_MUL: return "*=";
        case ASSIGN_DIV: return "/=";
    }
    return "<unknown-assign>";
}

static void print_type_node(const TypeNode *type, FILE *out, int indent) {
    print_indent(out, indent);
    if (type == NULL) {
        fputs("<null-type>\n", out);
        return;
    }

    switch (type->kind) {
        case TYPE_PRIMITIVE:
            fprintf(out, "TypePrimitive(%s)\n", prim_type_name(type->as.prim));
            break;
        case TYPE_POINTER:
            fputs("TypePointer\n", out);
            print_type_node(type->as.inner, out, indent + 1);
            break;
        case TYPE_SLICE:
            fputs("TypeSlice\n", out);
            print_type_node(type->as.inner, out, indent + 1);
            break;
        case TYPE_ARRAY:
            fprintf(out, "TypeArray(len=%llu)\n",
                    (unsigned long long)type->as.array.length);
            print_type_node(type->as.array.elem, out, indent + 1);
            break;
        case TYPE_NAMED:
            fprintf(out, "TypeNamed(%s)\n", safe_str(type->as.name));
            break;
        default:
            fprintf(out, "<unknown-type(%d)>\n", (int)type->kind);
            break;
    }
}

static void print_expr(const Expr *expr, FILE *out, int indent) {
    size_t i;

    print_indent(out, indent);
    if (expr == NULL) {
        fputs("<null-expr>\n", out);
        return;
    }

    switch (expr->kind) {
        case EXPR_INT_LIT:
            fprintf(out, "IntLit(%llu)\n", (unsigned long long)expr->as.int_val);
            break;
        case EXPR_FLOAT_LIT:
            fprintf(out, "FloatLit(%.15g)\n", expr->as.float_val);
            break;
        case EXPR_BOOL_LIT:
            fprintf(out, "BoolLit(%s)\n", expr->as.bool_val ? "true" : "false");
            break;
        case EXPR_NULL_LIT:
            fputs("NullLit\n", out);
            break;
        case EXPR_CHAR_LIT:
            fputs("CharLit(", out);
            print_escaped_char(out, expr->as.int_val);
            fprintf(out, ", byte=%llu)\n",
                    (unsigned long long)(expr->as.int_val & 0xFFu));
            break;
        case EXPR_STR_LIT:
            fprintf(out, "StrLit(len=%llu, ",
                    (unsigned long long)expr->as.str_val.len);
            print_escaped_string(out, expr->as.str_val.data, expr->as.str_val.len);
            fputs(")\n", out);
            break;
        case EXPR_IDENT:
            fprintf(out, "Ident(%s)\n", safe_str(expr->as.ident));
            break;
        case EXPR_ENUM_VARIANT:
            fprintf(out, "EnumVariant(%s::%s)\n",
                    safe_str(expr->as.enum_variant.enum_name),
                    safe_str(expr->as.enum_variant.variant_name));
            break;
        case EXPR_STRUCT_LIT:
            fprintf(out, "StructLit(%s, fields=%llu)\n",
                    safe_str(expr->as.struct_lit.type_name),
                    (unsigned long long)expr->as.struct_lit.field_count);
            if (expr->as.struct_lit.fields != NULL) {
                for (i = 0; i < expr->as.struct_lit.field_count; i++) {
                    const StructFieldInit *fi = &expr->as.struct_lit.fields[i];
                    print_indent(out, indent + 1);
                    fprintf(out, "FieldInit(%s)\n", safe_str(fi->name));
                    print_expr(fi->value, out, indent + 2);
                }
            } else if (expr->as.struct_lit.field_count > 0u) {
                print_indent(out, indent + 1);
                fputs("<null-fields>\n", out);
            }
            break;
        case EXPR_ARRAY_LIT:
            fprintf(out, "ArrayLit(len=%llu)\n",
                    (unsigned long long)expr->as.array_lit.element_count);
            if (expr->as.array_lit.elements != NULL) {
                for (i = 0; i < expr->as.array_lit.element_count; i++) {
                    print_expr(expr->as.array_lit.elements[i], out, indent + 1);
                }
            } else if (expr->as.array_lit.element_count > 0u) {
                print_indent(out, indent + 1);
                fputs("<null-elements>\n", out);
            }
            break;
        case EXPR_UNARY:
            fprintf(out, "Unary(%s)\n", unary_op_name(expr->as.unary.op));
            print_expr(expr->as.unary.operand, out, indent + 1);
            break;
        case EXPR_BINARY:
            fprintf(out, "Binary(%s)\n", binary_op_name(expr->as.binary.op));
            print_expr(expr->as.binary.left, out, indent + 1);
            print_expr(expr->as.binary.right, out, indent + 1);
            break;
        case EXPR_CAST:
            fputs("Cast\n", out);
            print_expr(expr->as.cast.expr, out, indent + 1);
            print_type_node(expr->as.cast.target_type, out, indent + 1);
            break;
        case EXPR_CALL:
            fprintf(out, "Call(args=%llu)\n",
                    (unsigned long long)expr->as.call.arg_count);
            print_indent(out, indent + 1);
            fputs("Callee\n", out);
            print_expr(expr->as.call.callee, out, indent + 2);
            if (expr->as.call.arg_count > 0u) {
                print_indent(out, indent + 1);
                fputs("Args\n", out);
                if (expr->as.call.args != NULL) {
                    for (i = 0; i < expr->as.call.arg_count; i++) {
                        print_expr(expr->as.call.args[i], out, indent + 2);
                    }
                } else {
                    print_indent(out, indent + 2);
                    fputs("<null-args>\n", out);
                }
            }
            break;
        case EXPR_FIELD:
            fprintf(out, "Field(%s)\n", safe_str(expr->as.field.field_name));
            print_expr(expr->as.field.object, out, indent + 1);
            break;
        case EXPR_INDEX:
            fputs("Index\n", out);
            print_indent(out, indent + 1);
            fputs("Object\n", out);
            print_expr(expr->as.index.object, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Idx\n", out);
            print_expr(expr->as.index.index, out, indent + 2);
            break;
        case EXPR_SLICE:
            fputs("Slice\n", out);
            print_indent(out, indent + 1);
            fputs("Object\n", out);
            print_expr(expr->as.slice.object, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Start\n", out);
            print_expr(expr->as.slice.start, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("End\n", out);
            print_expr(expr->as.slice.end, out, indent + 2);
            break;
        default:
            fprintf(out, "<unknown-expr(%d)>\n", (int)expr->kind);
            break;
    }
}

static void print_stmt(const Stmt *stmt, FILE *out, int indent) {
    size_t i;

    print_indent(out, indent);
    if (stmt == NULL) {
        fputs("<null-stmt>\n", out);
        return;
    }

    switch (stmt->kind) {
        case STMT_LET:
        case STMT_VAR:
            fprintf(out, "%s(%s)\n",
                    (stmt->kind == STMT_LET) ? "Let" : "Var",
                    safe_str(stmt->as.binding.name));
            if (stmt->as.binding.type != NULL) {
                print_indent(out, indent + 1);
                fputs("Type\n", out);
                print_type_node(stmt->as.binding.type, out, indent + 2);
            }
            print_indent(out, indent + 1);
            fputs("Init\n", out);
            print_expr(stmt->as.binding.init, out, indent + 2);
            break;
        case STMT_ASSIGN:
            fprintf(out, "Assign(%s)\n", assign_op_name(stmt->as.assign.op));
            print_indent(out, indent + 1);
            fputs("Target\n", out);
            print_expr(stmt->as.assign.target, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Value\n", out);
            print_expr(stmt->as.assign.value, out, indent + 2);
            break;
        case STMT_IF:
            fputs("If\n", out);
            print_indent(out, indent + 1);
            fputs("Cond\n", out);
            print_expr(stmt->as.if_stmt.cond, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Then\n", out);
            print_stmt(stmt->as.if_stmt.then_block, out, indent + 2);
            if (stmt->as.if_stmt.else_branch != NULL) {
                print_indent(out, indent + 1);
                fputs("Else\n", out);
                print_stmt(stmt->as.if_stmt.else_branch, out, indent + 2);
            }
            break;
        case STMT_WHILE:
            fputs("While\n", out);
            print_indent(out, indent + 1);
            fputs("Cond\n", out);
            print_expr(stmt->as.while_stmt.cond, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Body\n", out);
            print_stmt(stmt->as.while_stmt.body, out, indent + 2);
            break;
        case STMT_FOR:
            fprintf(out, "For(%s)\n", safe_str(stmt->as.for_stmt.var_name));
            print_indent(out, indent + 1);
            fputs("Start\n", out);
            print_expr(stmt->as.for_stmt.start, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("End\n", out);
            print_expr(stmt->as.for_stmt.end, out, indent + 2);
            print_indent(out, indent + 1);
            fputs("Body\n", out);
            print_stmt(stmt->as.for_stmt.body, out, indent + 2);
            break;
        case STMT_BREAK:
            fputs("Break\n", out);
            break;
        case STMT_CONTINUE:
            fputs("Continue\n", out);
            break;
        case STMT_RETURN:
            fputs("Return\n", out);
            if (stmt->as.return_stmt.value != NULL) {
                print_expr(stmt->as.return_stmt.value, out, indent + 1);
            }
            break;
        case STMT_ARENA:
            fprintf(out, "Arena(%s)\n", safe_str(stmt->as.arena_stmt.arena_name));
            print_stmt(stmt->as.arena_stmt.body, out, indent + 1);
            break;
        case STMT_BLOCK:
            fprintf(out, "Block(stmts=%llu)\n",
                    (unsigned long long)stmt->as.block.stmt_count);
            if (stmt->as.block.stmts != NULL) {
                for (i = 0; i < stmt->as.block.stmt_count; i++) {
                    print_stmt(stmt->as.block.stmts[i], out, indent + 1);
                }
            } else if (stmt->as.block.stmt_count > 0u) {
                print_indent(out, indent + 1);
                fputs("<null-stmts>\n", out);
            }
            break;
        case STMT_EXPR:
            fputs("ExprStmt\n", out);
            print_expr(stmt->as.expr_stmt.expr, out, indent + 1);
            break;
        default:
            fprintf(out, "<unknown-stmt(%d)>\n", (int)stmt->kind);
            break;
    }
}

static void print_decl(const Decl *decl, FILE *out, int indent) {
    size_t i;

    print_indent(out, indent);
    if (decl == NULL) {
        fputs("<null-decl>\n", out);
        return;
    }

    switch (decl->kind) {
        case DECL_IMPORT:
            fputs("Import(", out);
            print_escaped_string(out, decl->as.import_decl.path,
                                 decl->as.import_decl.path_len);
            fputs(")\n", out);
            break;
        case DECL_STRUCT:
            fprintf(out, "Struct(%s, fields=%llu)\n",
                    safe_str(decl->as.struct_decl.name),
                    (unsigned long long)decl->as.struct_decl.field_count);
            if (decl->as.struct_decl.fields != NULL) {
                for (i = 0; i < decl->as.struct_decl.field_count; i++) {
                    const StructFieldDecl *f = &decl->as.struct_decl.fields[i];
                    print_indent(out, indent + 1);
                    fprintf(out, "Field(%s)\n", safe_str(f->name));
                    print_type_node(f->type, out, indent + 2);
                }
            } else if (decl->as.struct_decl.field_count > 0u) {
                print_indent(out, indent + 1);
                fputs("<null-fields>\n", out);
            }
            break;
        case DECL_ENUM:
            fprintf(out, "Enum(%s, variants=%llu)\n",
                    safe_str(decl->as.enum_decl.name),
                    (unsigned long long)decl->as.enum_decl.variant_count);
            if (decl->as.enum_decl.variants != NULL) {
                for (i = 0; i < decl->as.enum_decl.variant_count; i++) {
                    print_indent(out, indent + 1);
                    fprintf(out, "Variant(%s)\n",
                            safe_str(decl->as.enum_decl.variants[i]));
                }
            } else if (decl->as.enum_decl.variant_count > 0u) {
                print_indent(out, indent + 1);
                fputs("<null-variants>\n", out);
            }
            break;
        case DECL_EXTERN_FN:
        case DECL_FN:
            fprintf(out, "%s(%s, params=%llu)\n",
                    (decl->kind == DECL_EXTERN_FN) ? "ExternFn" : "Fn",
                    safe_str(decl->as.fn_decl.name),
                    (unsigned long long)decl->as.fn_decl.param_count);
            if (decl->as.fn_decl.param_count > 0u) {
                print_indent(out, indent + 1);
                fputs("Params\n", out);
                if (decl->as.fn_decl.params != NULL) {
                    for (i = 0; i < decl->as.fn_decl.param_count; i++) {
                        const ParamDecl *p = &decl->as.fn_decl.params[i];
                        print_indent(out, indent + 2);
                        fprintf(out, "Param(%s)\n", safe_str(p->name));
                        print_type_node(p->type, out, indent + 3);
                    }
                } else {
                    print_indent(out, indent + 2);
                    fputs("<null-params>\n", out);
                }
            }
            print_indent(out, indent + 1);
            fputs("ReturnType\n", out);
            print_type_node(decl->as.fn_decl.return_type, out, indent + 2);
            if (decl->kind == DECL_FN) {
                print_indent(out, indent + 1);
                fputs("Body\n", out);
                print_stmt(decl->as.fn_decl.body, out, indent + 2);
            }
            break;
        default:
            fprintf(out, "<unknown-decl(%d)>\n", (int)decl->kind);
            break;
    }
}

void ast_print_program(const Program *prog, FILE *out) {
    size_t i;

    if (out == NULL) {
        out = stdout;
    }
    if (prog == NULL) {
        fputs("<null-program>\n", out);
        return;
    }

    fprintf(out, "Program(decls=%llu)\n", (unsigned long long)prog->decl_count);
    if (prog->decls == NULL) {
        if (prog->decl_count > 0u) {
            print_indent(out, 1);
            fputs("<null-decls>\n", out);
        }
        return;
    }

    for (i = 0; i < prog->decl_count; i++) {
        print_decl(prog->decls[i], out, 1);
    }
}
