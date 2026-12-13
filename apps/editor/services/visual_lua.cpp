#include "visual_lua.hpp"
#include <lua.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include "../core/distribution_paths.hpp"
#include <rapidjson/document.h>

namespace editor::ui::visual_lua {
namespace {
bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
std::size_t long_end(const std::string& s, std::size_t at) {
    if (at >= s.size() || s[at] != '[') return at;
    auto p = at + 1;
    while (p < s.size() && s[p] == '=') ++p;
    if (p == s.size() || s[p] != '[') return at;
    const auto close = "]" + s.substr(at + 1, p - at - 1) + "]";
    const auto end = s.find(close, p + 1);
    return end == std::string::npos ? s.size() : end + close.size();
}
// Partition source without rewriting bytes. Control headers can span lines;
// compact bodies are split at lexical keywords, never inside strings/comments.
std::vector<std::string> units(const std::string& source) {
    const auto tokens = lex(source);
    std::vector<std::string> result;
    std::size_t start = 0;
    int brackets = 0;
    bool header = false;
    const auto split = [&](std::size_t end) {
        if (end > start) { result.push_back(source.substr(start, end-start)); start=end; }
    };
    std::size_t previous = 0;
    for (std::size_t i=0; i<tokens.size(); ++i) {
        const auto& t=tokens[i];
        if (!brackets && !header) {
            const auto newline=source.find('\n',previous);
            if(newline<t.begin) split(newline+1);
        }
        if (!t.literal && !brackets) {
            if(t.text=="end" || t.text=="else" || t.text=="elseif" || t.text=="until") split(t.begin);
            if(t.text=="if" || t.text=="elseif" || t.text=="for" || t.text=="while") header=true;
            if(t.text=="then" || t.text=="do" || t.text=="else" || t.text=="end") {
                header=false;
                // Keep separating whitespace with the header/closing keyword.
                auto end=t.end;
                while(end<source.size() && std::isspace(static_cast<unsigned char>(source[end]))) {
                    if(source[end++]=='\n') break;
                }
                split(end);
            }
        }
        if(!t.literal) {
            if(t.text=="(" || t.text=="{" || t.text=="[") ++brackets;
            if(t.text==")" || t.text=="}" || t.text=="]") --brackets;
        }
        previous=t.end;
    }
    split(source.size());
    return result;
}
std::vector<token> code_tokens(const std::string& text) {
    auto tokens=lex(text);
    std::erase_if(tokens,[](const token& t){return t.comment;});
    return tokens;
}
kind classify(const std::vector<token>& t) {
    if (t.empty()) return kind::raw;
    const auto& first = t.front().text;
    const auto& last = t.back().text;
    if ((first == "function" || (first == "local" && t.size() > 1 && t[1].text == "function")) && last == ")") return kind::function;
    if (first == "if" && last == "then") return kind::condition;
    if ((first == "elseif" && last == "then") || (first == "else" && t.size() == 1)) return kind::branch;
    if (first == "for" && last == "do") return kind::loop;
    if (first == "while" && last == "do") return kind::while_loop;
    if (first == "repeat" && t.size() == 1) return kind::repeat;
    if (first == "do" && t.size() == 1) return kind::scope;
    // Avoid exposing fragments of unsupported anonymous functions.
    for (const auto& v : t)
        if (!v.literal && (v.text == "function" || v.text == "end" || v.text == "then" || v.text == "do" || v.text == "until")) return kind::raw;
    if (first == "local" || std::any_of(t.begin(), t.end(), [](const token& v) { return v.text == "="; })) return kind::assignment;
    return kind::command;
}
struct parser {
    std::vector<std::string> lines;
    std::size_t at{};
    std::uint64_t next{1};
    bool failed{};
    std::vector<block> body(bool nested, unsigned depth=0) {
        if(depth>128) {failed=true;return {};}
        std::vector<block> out;
        while (at < lines.size()) {
            auto tokens = code_tokens(lines[at]);
            if (!tokens.empty() && (tokens[0].text == "end" || tokens[0].text == "until" || tokens[0].text == "else" || tokens[0].text == "elseif")) {
                if (nested) return out;
                failed = true;
            }
            block value{next++, classify(tokens), lines[at++], {}, {}};
            const bool container = value.type == kind::function || value.type == kind::condition || value.type == kind::loop || value.type == kind::while_loop || value.type == kind::scope || value.type == kind::repeat;
            if (container) {
                value.children = body(true,depth+1);
                if (value.type == kind::condition) {
                    while (at < lines.size()) {
                        auto branch_tokens = code_tokens(lines[at]);
                        if (branch_tokens.empty() || (branch_tokens[0].text != "else" && branch_tokens[0].text != "elseif")) break;
                        block branch{next++, kind::branch, lines[at++], {}, {}};
                        branch.children = body(true,depth+1);
                        value.children.push_back(std::move(branch));
                    }
                }
                if (at == lines.size()) { failed = true; return out; }
                auto closing = code_tokens(lines[at]);
                if (closing.empty() || (value.type == kind::repeat ? closing[0].text != "until" : closing[0].text != "end")) { failed = true; return out; }
                // A closing line with subsequent statements cannot be rewritten independently.
                if (value.type != kind::repeat && closing.size() != 1) failed = true;
                value.tail = lines[at++];
            }
            if(value.type==kind::raw && !out.empty() && out.back().type==kind::raw) out.back().head+=value.head;
            else out.push_back(std::move(value));
        }
        return out;
    }
};
}
std::vector<token> lex(const std::string& source) {
    std::vector<token> tokens;
    for (std::size_t p = 0; p < source.size();) {
        if (std::isspace(static_cast<unsigned char>(source[p]))) { ++p; continue; }
        if (source.compare(p, 2, "--") == 0) {
            const auto begin=p;
            const auto end = long_end(source, p + 2);
            if (end != p + 2) p = end;
            else { p = source.find('\n', p); if (p == std::string::npos) p=source.size(); }
            tokens.push_back({source.substr(begin,p-begin),begin,p,true,true});
            continue;
        }
        const auto begin = p;
        bool literal = false;
        const auto end = long_end(source, p);
        if (end != p) { p = end; literal = true; }
        else if (source[p] == '\'' || source[p] == '"') {
            const auto quote = source[p++]; literal = true;
            while (p < source.size()) {
                if (source[p] == '\\') { p = std::min(p + 2, source.size()); continue; }
                if (source[p++] == quote) break;
            }
        } else if (word(source[p])) { while (p < source.size() && word(source[p])) ++p; }
        else {
            ++p;
            if (p < source.size() && (source.substr(begin,2) == "==" || source.substr(begin,2) == "~=" || source.substr(begin,2) == "<=" || source.substr(begin,2) == ">=" || source.substr(begin,2) == ".." || source.substr(begin,2) == "::")) ++p;
        }
        tokens.push_back({source.substr(begin,p-begin),begin,p,literal});
    }
    return tokens;
}
std::vector<block> parse(const std::string& source) {
    if (source.empty()) return {};
    std::string error;
    if(!validate(source,error)) return {{1,kind::raw,source,{},{}}};
    parser p{units(source)};
    auto result = p.body(false);
    if (p.failed || emit(result) != source) return {{1,kind::raw,source,{},{}}};
    return result;
}
std::string emit(const std::vector<block>& blocks) {
    std::string source;
    for (const auto& value : blocks) source += value.head + emit(value.children) + value.tail;
    return source;
}
bool validate(const std::string& source, std::string& error) {
    std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), &lua_close);
    luaL_openlibs(state.get());
    if (!state) { error = "Não foi possível criar o verificador Lua."; return false; }
    const int status = luaL_loadbufferx(state.get(), source.data(), source.size(), "visual", "t");
    if (status != LUA_OK) { error = lua_tostring(state.get(), -1); return false; }
    error.clear(); return true;
}
const char* label(kind type) {
    switch(type) {
    case kind::function: return "Função / evento";
    case kind::condition: return "Se";
    case kind::branch: return "Senão";
    case kind::loop: return "Repetir";
    case kind::while_loop: return "Enquanto";
    case kind::scene_load: return "Trocar cena";
    case kind::repeat: return "Repetir até";
    case kind::scope: return "Escopo";
    case kind::assignment: return "Variável / atribuição";
    case kind::command: return "Comando";
    default: return "Lua preservado";
    }
}
block make(kind type, std::uint64_t id, const std::string& nl) {
    block b{id,type,{},{},{}};
    switch(type) {
    case kind::function: b.head="function update()"; b.tail="end"+nl; break;
    case kind::condition: b.head="if true then"; b.tail="end"+nl; break;
    case kind::while_loop: b.head="while true do"; b.tail="end"+nl; break;
    case kind::scene_load: b.head="SceneManager.LoadScene(\"assets/next.scene\")"; break;
    case kind::loop: b.head="for i = 1, 10 do"; b.tail="end"+nl; break;
    case kind::repeat: b.head="repeat"; b.tail="until true"+nl; break;
    case kind::scope: b.head="do"; b.tail="end"+nl; break;
    case kind::assignment: b.head="local value = 0"; break;
    case kind::branch: b.head="else"; break;
    default: b.head="Debug.Log(\"Olá\")"; break;
    }
    b.head+=nl; return b;
}
std::vector<transition> transitions(const std::string& source) {
    const auto tokens = code_tokens(source);
    std::vector<transition> result;
    for (std::size_t i=0; i+3<tokens.size(); ++i) {
        if (tokens[i].literal || tokens[i].text!="SceneManager" || tokens[i+1].text!="." || tokens[i+3].text!="(") continue;
        if (i && (tokens[i-1].text=="function" || tokens[i-1].text=="." || tokens[i-1].text==":")) continue;
        if (tokens[i+2].text=="ReloadScene") { result.push_back({{},false,true}); continue; }
        if (tokens[i+2].text!="LoadScene") continue;
        if (i+5<tokens.size() && tokens[i+4].literal && tokens[i+5].text==")") {
            // Decode using Lua's own string grammar without running user code.
            const auto expression="return "+tokens[i+4].text;
            std::unique_ptr<lua_State,decltype(&lua_close)> state(luaL_newstate(),&lua_close);
            if (state && luaL_loadbufferx(state.get(),expression.data(),expression.size(),"literal","t")==LUA_OK && lua_pcall(state.get(),0,1,0)==LUA_OK) {
                std::size_t size{}; const char* text=lua_tolstring(state.get(),-1,&size);
                if(text) { result.push_back({std::string(text,size),false,false}); continue; }
            }
        }
        result.push_back({{},true,false});
    }
    return result;
}
}

namespace editor::ui::visual_lua {
namespace {
block* find_block(std::vector<block>& values,std::uint64_t id) {
    for(auto& b:values) { if(b.id==id) return &b; if(auto* found=find_block(b.children,id)) return found; }
    return nullptr;
}
const block* find_block(const std::vector<block>& values,std::uint64_t id) {
    for(const auto& b:values) { if(b.id==id) return &b; if(const auto* found=find_block(b.children,id)) return found; }
    return nullptr;
}
std::vector<block>* parent_list(std::vector<block>& values,std::uint64_t id) {
    for(auto& b:values) { if(b.id==id) return &values; if(auto* found=parent_list(b.children,id)) return found; }
    return nullptr;
}
bool container(kind k) { return k==kind::function || k==kind::condition || k==kind::loop || k==kind::while_loop || k==kind::repeat || k==kind::scope || k==kind::branch; }
void terminate(std::vector<block>& values,const std::string& nl) {
    if(values.empty()) return;
    auto& last=values.back();
    auto& text=last.tail.empty()?last.head:last.tail;
    if(!text.empty() && text.back()!='\n') text+=nl;
}
}
namespace {
// Lexical ranges keep comments, nested expressions and original formatting intact.
std::vector<slot> arguments(const std::vector<token>& t, std::size_t first, std::size_t last, unsigned level=0) {
    std::vector<slot> result;
    if(first>=last || level>32) return result;
    std::size_t start=first;
    int depth=0, functions=0;
    for(std::size_t i=first;i<=last;++i) {
        if(i<last && !t[i].literal) {
            if(t[i].text=="function") ++functions;
            if(t[i].text=="end" && functions) --functions;
            if(t[i].text=="(" || t[i].text=="[" || t[i].text=="{") ++depth;
            if(t[i].text==")" || t[i].text=="]" || t[i].text=="}") --depth;
        }
        if(i==last || (!depth && !functions && !t[i].literal && t[i].text==",")) {
            if(start==i) return {};
            if(i-start>=3 && (t[start].text=="Vector3" || t[start].text=="Color") && t[start+1].text=="(" && t[i-1].text==")") {
                int balance=0; bool whole=true;
                for(auto n=start+1;n<i-1;++n) if(!t[n].literal) {
                    if(t[n].text=="(") ++balance;
                    if(t[n].text==")" && --balance==0) {whole=false;break;}
                }
                auto components=whole?arguments(t,start+2,i-1,level+1):std::vector<slot>{};
                const std::vector<std::string> names=t[start].text=="Vector3"?std::vector<std::string>{"X","Y","Z"}:std::vector<std::string>{"R","G","B","A"};
                if(components.size()==names.size()) {
                    for(std::size_t n=0;n<components.size();++n) {components[n].label=names[n];result.push_back(components[n]);}
                } else result.push_back({"Valor",t[start].begin,t[i-1].end,false});
            } else result.push_back({"Valor",t[start].begin,t[i-1].end,false});
            start=i+1;
        }
    }
    return result;
}
struct call_shape { std::string key; std::vector<slot> fields; };
call_shape shape(const std::string& source) {
    auto t=code_tokens(source);
    if(t.empty()) return {};
    std::vector<slot> fields;
    std::size_t first=0;
    int depth=0;
    for(std::size_t i=0;i<t.size();++i) {
        if(!t[i].literal && t[i].text=="(") ++depth;
        if(!t[i].literal && t[i].text==")") --depth;
        if(!depth && !t[i].literal && t[i].text=="=") {
            if(i==0 || i+1==t.size()) return {};
            first=i+1;
            if(t[0].text!="local") {
                if(i<3 || t[i-2].text!=".") return {};
                fields.push_back({"Alvo",t[0].begin,t[i-2].begin,false});
                fields.push_back({"Propriedade",t[i-1].begin,t[i-1].end,false});
                auto values=arguments(t,first,t.size());
                fields.insert(fields.end(),values.begin(),values.end());
                std::string key="property:";
                for(std::size_t n=0;n<i;++n) key+=t[n].text;
                return {key,fields};
            }
            fields.push_back({"Resultado",t[1].begin,t[i-1].end,false});
            break;
        }
    }
    if(t.back().text!=")") {
        std::string key;
        for(std::size_t i=first;i<t.size();++i) key+=t[i].text;
        if(fields.empty()) return {};
        if(t.size()>=first+3 && t[t.size()-2].text==".") {
            fields.push_back({"Alvo",t[first].begin,t[t.size()-2].begin,false});
            fields.push_back({"Propriedade",t.back().begin,t.back().end,false});
        } else fields.push_back({"Valor",t[first].begin,t.back().end,false});
        return {key,fields};
    }
    // Find the opening parenthesis of the outer call, skipping calls in receivers.
    depth=0; std::size_t open=t.size();
    for(std::size_t i=t.size();i-->first;) {
        if(t[i].literal) continue;
        if(t[i].text==")") ++depth;
        if(t[i].text=="(" && --depth==0) {open=i;break;}
    }
    if(open==t.size() || open==first) return {};
    std::string key;
    if(open>=first+3 && t[open-2].text==":") {
        key=":"+t[open-1].text;
        fields.push_back({"Alvo",t[first].begin,t[open-2].begin,false});
    } else for(std::size_t i=first;i<open;++i) key+=t[i].text;
    if (key == ":Play" || key == ":Pause" || key == ":Stop") {
        for (std::size_t i=first; i+3<open; ++i) {
            if (t[i].text == "GetComponent" && t[i+1].text == "(" && t[i+2].literal &&
                (t[i+2].text == "\"SoundPlayer\"" || t[i+2].text == "'SoundPlayer'")) {
                key += "/SoundPlayer";
                break;
            }
        }
    }
    auto args=arguments(t,open+1,t.size()-1);
    if (key == ":SetUniform" || key == ":RemoveUniform") key += "/" + std::to_string(args.size());
    fields.insert(fields.end(),args.begin(),args.end());
    return {key,fields};
}
}
const std::vector<command>& commands() {
    static const std::vector<command> catalog = [] {
#ifdef COMMONS_ASSET_DIR
        const auto path = distribution::path("assets/lua/visual_commands.json", COMMONS_ASSET_DIR "/lua/visual_commands.json");
#else
        const auto path = distribution::path("assets/lua/visual_commands.json", "commons/assets/lua/visual_commands.json");
#endif
        std::ifstream file(path);
        if (!file) throw std::runtime_error("Não foi possível abrir o catálogo visual Lua: " + path.string());
        const std::string json{std::istreambuf_iterator<char>(file), {}};
        if (file.bad()) throw std::runtime_error("Leitura incompleta do catálogo visual Lua: " + path.string());
        rapidjson::Document document;
        document.Parse(json.c_str());
        if (document.HasParseError() || !document.IsArray())
            throw std::runtime_error("Catálogo visual Lua inválido: " + path.string());

        std::vector<command> result;
        result.reserve(document.Size());
        for (const auto& entry : document.GetArray()) {
            if (!entry.IsObject() || !entry.HasMember("category") || !entry["category"].IsString() ||
                !entry.HasMember("title") || !entry["title"].IsString() ||
                !entry.HasMember("source") || !entry["source"].IsString() ||
                !entry.HasMember("arguments") || !entry["arguments"].IsArray())
                throw std::runtime_error("Entrada inválida no catálogo visual Lua: " + path.string());
            command value{entry["category"].GetString(), entry["title"].GetString(),
                entry["source"].GetString(), {}};
            for (const auto& argument : entry["arguments"].GetArray()) {
                if (!argument.IsString())
                    throw std::runtime_error("Argumento inválido no catálogo visual Lua: " + path.string());
                value.arguments.emplace_back(argument.GetString());
            }
            result.push_back(std::move(value));
        }
        return result;
    }();
    return catalog;
}
const command* describe(const block& value) {
    if(value.type==kind::function) {
        const auto t=code_tokens(value.head);
        if(t.size()>=4 && t[0].text=="function" &&
            (t[1].text=="onCreate" || t[1].text=="onCollide" || t[1].text=="onUpdate" ||
                t[1].text=="setup" || t[1].text=="update"))
            for(const auto& c:commands()) if(c.category=="Eventos" &&
                c.source.starts_with("function "+t[1].text+"(")) return &c;
        return nullptr;
    }
    if(value.type!=kind::command && value.type!=kind::scene_load && value.type!=kind::assignment) return nullptr;
    const auto key=shape(value.head).key;
    if(key.empty()) return nullptr;
    static const auto keys=[] {
        std::vector<std::string> result;
        for(const auto& c:commands()) result.push_back(shape(c.source).key);
        return result;
    }();
    for(std::size_t i=0;i<keys.size();++i) if(keys[i]==key) return &commands()[i];
    const auto property=key.starts_with("property:properties.")?"Definir propriedade do script":key.starts_with("properties.")?"Ler propriedade do script":"";
    if(*property) for(const auto& c:commands()) if(c.title==property) return &c;
    return nullptr;
}
std::string title(const block& value) {
    if(const auto* c=describe(value)) return c->title;
    if(value.type==kind::assignment && shape(value.head).key.starts_with("property:")) return "Definir propriedade";
    const auto t=code_tokens(value.head);
    if(value.type==kind::raw && t.empty()) return "Comentários / propriedades";
    if(value.type==kind::command && !t.empty() && t[0].text=="return") return "Retornar";
    if(value.type==kind::function && t.size()>2) return "Função: "+t[t[0].text=="local"?2:1].text;
    if(value.type==kind::assignment && t.size()>1) {
        const auto first=t[0].text=="local"?1u:0u;
        return std::string(t.size()==2?"Declarar: ":"Calcular: ")+t[first].text;
    }
    return label(value.type);
}
std::vector<slot> slots(const block& b) {
    if(const auto* c=describe(b); c && b.type!=kind::function) {
        auto result=shape(b.head).fields; std::size_t n=0;
        for (auto& field:result) {
            if (field.label == "Alvo" && c->title == "Interpolar vetor") field.label = "A";
            if (field.label == "Valor") {
                if (n < c->arguments.size()) field.label = c->arguments[n];
                else field.label = "Argumento " + std::to_string(n + 1);
                ++n;
            }
        }
        return result;
    }
    if(b.type==kind::assignment) {
        auto parsed=shape(b.head);
        if(parsed.key.starts_with("property:")) return parsed.fields;
    }
    const auto t=code_tokens(b.head);
    if(t.empty() || b.type==kind::raw) return {{"Lua",0,b.head.size(),false}};
    if(b.type==kind::condition || (b.type==kind::branch && t[0].text=="elseif") || b.type==kind::loop || b.type==kind::while_loop)
        return {{(b.type==kind::loop || b.type==kind::while_loop)?"Limites / condição":"Condição",t.size()>2?t[1].begin:t[0].end,t.size()>2?t[t.size()-2].end:t.back().begin,false}};
    if(b.type==kind::function) {
        if(const auto* c=describe(b); c && c->title=="Ao colidir com objeto" && t.size()>4)
            return {{"Outro objeto",t[3].begin,t[3].end,false}};
        const auto start=t[0].text=="local" && t.size()>2?t[2].begin:(t.size()>1?t[1].begin:t[0].end);
        return {{"Nome e parâmetros",start,t.back().end,false}};
    }
    if(b.type==kind::repeat) {
        const auto tail=code_tokens(b.tail);
        if(tail.size()>1) return {{"Até",tail[1].begin,tail.back().end,true}};
        return {};
    }
    if(b.type==kind::branch || b.type==kind::scope) return {};
    if(t[0].text=="return") return t.size()==1?std::vector<slot>{}:std::vector<slot>{{"Valores",t[1].begin,t.back().end,false}};
    if(b.type==kind::assignment && t.size()==2 && t[0].text=="local") return {{"Variável",t[1].begin,t[1].end,false}};
    for(std::size_t i=1;i+1<t.size();++i) if(t[i].text=="=")
        return {{"Variável",t[0].text=="local"?t[1].begin:t[0].begin,t[i-1].end,false},{"Valor",t[i+1].begin,t.back().end,false}};
    if(t.back().text==")") {
        auto paren=std::find_if(t.begin(),t.end(),[](const token& v){return v.text=="(";});
        if(paren!=t.end()) return {{"Ação",t[0].begin,paren->begin,false},{"Argumentos",paren->end,t.back().begin,false}};
    }
    return {{"Comando",t[0].begin,t.back().end,false}};
}
void document::load(const std::string& source) { m_blocks=parse(source); m_undo.clear(); m_redo.clear(); }
const block* document::find(std::uint64_t id) const { return find_block(m_blocks,id); }
void document::remember(const std::string& previous) {
    if(previous==source()) return;
    m_undo.push_back(previous); if(m_undo.size()>100) m_undo.erase(m_undo.begin()); m_redo.clear();
}
bool document::replace(std::uint64_t id,const std::string& head,const std::string& tail) {
    auto* b=find_block(m_blocks,id); if(!b) return false;
    const auto previous=source(); b->head=head; b->tail=tail; remember(previous); return true;
}
bool document::edit(std::uint64_t id,std::size_t index,const std::string& value) {
    auto* b=find_block(m_blocks,id); if(!b) return false;
    const auto fields=slots(*b); if(index>=fields.size()) return false;
    const auto field=fields[index]; const auto previous=source();
    auto& text=field.tail?b->tail:b->head;
    text.replace(field.begin,field.end-field.begin,value); remember(previous); return true;
}
bool document::insert(std::uint64_t parent,kind type,std::uint64_t before_id) {
    auto* p=parent?find_block(m_blocks,parent):nullptr;
    if(parent && (!p || !container(p->type))) return false;
    if(type==kind::branch && (!p || p->type!=kind::condition)) return false;
    if(type==kind::branch && std::any_of(p->children.begin(),p->children.end(),[](const block& b){const auto t=code_tokens(b.head);return b.type==kind::branch && !t.empty() && t[0].text=="else";})) return false;
    const auto& destination=p?p->children:m_blocks;
    if(before_id && std::none_of(destination.begin(),destination.end(),[&](const block& b){return b.id==before_id;})) return false;
    const auto previous=source(); const auto nl=previous.find("\r\n")!=std::string::npos?"\r\n":"\n";
    std::uint64_t id=1;
    auto scan=[&](auto&& self,const std::vector<block>& values)->void { for(const auto& b:values) {id=std::max(id,b.id+1); self(self,b.children);} }; scan(scan,m_blocks);
    auto& values=p?p->children:m_blocks; terminate(values,nl);
    const auto before=type==kind::branch?values.end():std::find_if(values.begin(),values.end(),[&](const block& b){return before_id?b.id==before_id:b.type==kind::branch;});
    values.insert(before,make(type,id,nl)); remember(previous); return true;
}
bool document::insert_command(std::uint64_t parent, std::size_t index, std::uint64_t before) {
    if(index>=commands().size()) return false;
    auto* p=parent?find_block(m_blocks,parent):nullptr;
    if(parent && (!p || !container(p->type))) return false;
    auto& values=p?p->children:m_blocks;
    if(before && std::none_of(values.begin(),values.end(),[&](const block& b){return b.id==before;})) return false;
    const auto previous=source();
    const std::string nl=previous.find("\r\n")!=std::string::npos?"\r\n":"\n";
    auto added=parse(commands()[index].source+nl);
    if(added.size()!=1) return false;
    std::uint64_t id=1;
    auto scan=[&](auto&& self,const std::vector<block>& list)->void {for(const auto& b:list){id=std::max(id,b.id+1);self(self,b.children);}};
    scan(scan,m_blocks); added[0].id=id;
    terminate(values,nl);
    auto at=std::find_if(values.begin(),values.end(),[&](const block& b){return before?b.id==before:b.type==kind::branch;});
    values.insert(at,std::move(added[0]));remember(previous);return true;
}
std::string document::copy(std::uint64_t id) const {
    const auto* b=find(id); return b?emit({*b}):std::string{};
}
bool document::paste(std::uint64_t parent, const std::string& text, std::uint64_t before, std::string* error) {
    if(error) error->clear();
    if(text.empty()) return false;
    auto* p=parent?find_block(m_blocks,parent):nullptr;
    if(parent && (!p || !container(p->type))) return false;
    auto& values=p?p->children:m_blocks;
    if(before && std::none_of(values.begin(),values.end(),[&](const block& b){return b.id==before;})) return false;
    auto added=parse(text);
    if(added.empty()) return false;
    const auto previous=source();
    const std::string nl=previous.find("\r\n")!=std::string::npos?"\r\n":"\n";
    std::uint64_t next=1;
    auto scan=[&](auto&& self,const std::vector<block>& list)->void {for(const auto& b:list){next=std::max(next,b.id+1);self(self,b.children);}};
    scan(scan,m_blocks);
    auto identify=[&](auto&& self,std::vector<block>& list)->void {for(auto& b:list){b.id=next++;self(self,b.children);}};
    const auto previous_blocks=m_blocks;
    identify(identify,added);terminate(values,nl);terminate(added,nl);
    auto at=std::find_if(values.begin(),values.end(),[&](const block& b){return before?b.id==before:b.type==kind::branch;});
    values.insert(at,std::make_move_iterator(added.begin()),std::make_move_iterator(added.end()));
    std::string diagnostic;
    if(!validate(source(),diagnostic)) {m_blocks=previous_blocks;if(error) *error=diagnostic;return false;}
    remember(previous);return true;
}
bool document::erase(std::uint64_t id) {
    auto* list=parent_list(m_blocks,id); if(!list) return false;
    const auto previous=source(); std::erase_if(*list,[&](const block& b){return b.id==id;}); remember(previous); return true;
}
bool document::move(std::uint64_t id,std::uint64_t parent,std::uint64_t before) {
    auto* b=find_block(m_blocks,id); auto* p=parent?find_block(m_blocks,parent):nullptr;
    if(!b || id==parent || id==before || (parent && (!p || !container(p->type))) || find_block(b->children,parent) || find_block(b->children,before)) return false;
    if(b->type==kind::branch && (!p || p->type!=kind::condition)) return false;
    auto* dest=p?&p->children:&m_blocks;
    if(before && std::none_of(dest->begin(),dest->end(),[&](const block& n){return n.id==before;})) return false;
    const auto previous=source(); block value=*b;
    auto* old=parent_list(m_blocks,id); std::erase_if(*old,[&](const block& n){return n.id==id;});
    // Erasing can relocate vector entries; resolve the destination again.
    p=parent?find_block(m_blocks,parent):nullptr; dest=p?&p->children:&m_blocks;
    const auto nl=previous.find("\r\n")!=std::string::npos?"\r\n":"\n";
    terminate(*dest,nl);
    if(!value.tail.empty() && value.tail.back()!='\n') value.tail+=nl;
    else if(value.tail.empty() && !value.head.empty() && value.head.back()!='\n') value.head+=nl;
    auto at=std::find_if(dest->begin(),dest->end(),[&](const block& n){return n.id==before;});
    if(!before && value.type!=kind::branch) at=std::find_if(dest->begin(),dest->end(),[](const block& n){return n.type==kind::branch;});
    dest->insert(at,std::move(value)); remember(previous); return true;
}
bool document::undo() { if(m_undo.empty()) return false; m_redo.push_back(source()); m_blocks=parse(m_undo.back()); m_undo.pop_back(); return true; }
bool document::redo() { if(m_redo.empty()) return false; m_undo.push_back(source()); m_blocks=parse(m_redo.back()); m_redo.pop_back(); return true; }
}
