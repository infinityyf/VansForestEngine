#include "VansParticleGraphProgram.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
using Value = Vans::VansSerializedValue;
using Kind = Value::Kind;
using Nodes = std::unordered_map<uint32_t, Value*>;

[[noreturn]] void Fail(const std::string& why)
{
    throw std::invalid_argument("Particle graph " + why);
}

const Value& Required(const Value& object, const char* key)
{
    const auto* field = Vans::FindObjectField(object, key);
    if (!field) Fail(std::string("requires ") + key);
    return *field;
}

const std::vector<Value>& Array(const Value& object, const char* key)
{
    const auto& field = Required(object, key);
    if (field.kind != Kind::Array) Fail(std::string(key) + " must be an array");
    return field.arrayItems;
}

uint32_t Id(const Value& field)
{
    if (field.kind != Kind::Int || field.intValue <= 0 || field.intValue > UINT32_MAX)
        Fail("requires a positive 32-bit node identity");
    return static_cast<uint32_t>(field.intValue);
}

Nodes IndexNodes(Value& root)
{
    Nodes nodes;
    const auto add = [&](Value& node)
    {
        const uint32_t id = Id(Required(node, "nodeId"));
        if (!nodes.emplace(id, &node).second) Fail("duplicate node " + std::to_string(id));
    };
    auto* emitters = Vans::FindObjectField(root, "emitters");
    if (!emitters || emitters->kind != Kind::Array) Fail("requires emitter array");
    for (auto& emitter : emitters->arrayItems)
    {
        add(emitter);
        for (const auto* stage : {"initialize", "update", "outputs"})
        {
            auto* stack = Vans::FindObjectField(emitter, stage);
            if (!stack || stack->kind != Kind::Array) Fail(std::string("missing stack ") + stage);
            for (auto& item : stack->arrayItems) add(item);
        }
    }
    return nodes;
}

// 端口类型从被保存的强类型定义推导，源 JSON 里写作 1 的浮点值也能正确辨认。
enum class Type : uint8_t { Bool, Int, Float, Float2, Float3, Float4 };
constexpr std::array<const char*,6> Types{"Bool", "Int", "Float", "Float2", "Float3", "Float4"};
struct Data
{
    Type type = Type::Float;
    std::array<double,4> lanes{};
    unsigned Width() const { return type < Type::Float2 ? 1u : unsigned(type) - 1; }
    Value Encode() const
    {
        if (type == Type::Bool) return Value::Bool(lanes[0] != 0);
        if (type == Type::Int) return Value::Int(static_cast<int64_t>(lanes[0]));
        if (type == Type::Float) return Value::Float(lanes[0]);
        Value value = Value::Array({});
        for (unsigned i=0; i<Width(); ++i) value.arrayItems.push_back(Value::Float(lanes[i]));
        return value;
    }
};

double Number(const Value& input, const std::string& where)
{
    if (input.kind != Kind::Int && input.kind != Kind::Float) Fail(where + " requires numeric input");
    const auto n = Vans::ReadSerializedNumber(input);
    if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max()) Fail(where + " outside float range");
    return n;
}

Data ReadData(Type type, const Value& value, const std::string& where)
{
    Data result{type};
    if (type == Type::Bool)
    {
        if (value.kind != Kind::Bool) Fail(where + " expects Bool");
        result.lanes[0] = value.boolValue;
    }
    else if (type == Type::Int)
    {
        if (value.kind != Kind::Int || value.intValue < INT32_MIN || value.intValue > INT32_MAX)
            Fail(where + " expects Int");
        result.lanes[0] = double(value.intValue);
    }
    else if (type == Type::Float) result.lanes[0] = Number(value, where);
    else
    {
        if (value.kind != Kind::Array || value.arrayItems.size() != result.Width())
            Fail(where + " expects " + Types[unsigned(type)]);
        for (unsigned i=0;i<result.Width();++i) result.lanes[i] = Number(value.arrayItems[i], where);
    }
    return result;
}

Type InputType(const Value& value, const std::string& where)
{
    if (value.kind == Kind::Bool) return Type::Bool;
    if (value.kind == Kind::Int) return Type::Int;
    if (value.kind == Kind::Float) return Type::Float;
    if (value.kind == Kind::Array && value.arrayItems.size() >= 2 && value.arrayItems.size() <= 4 &&
        std::all_of(value.arrayItems.begin(), value.arrayItems.end(), [](const auto& x){return x.kind == Kind::Float;}))
        return Type(value.arrayItems.size() + 1);
    Fail(where + " is not a numeric, vector or Boolean input");
}

enum class Operation : uint8_t { Add, Subtract, Multiply, Divide, Minimum, Maximum, Lerp, Clamp, Select };
struct Operator { const char* name; Operation code; size_t arity; };
constexpr Operator Operators[] = {
    {"Add", Operation::Add, 2}, {"Subtract", Operation::Subtract, 2}, {"Multiply", Operation::Multiply, 2},
    {"Divide", Operation::Divide, 2}, {"Min", Operation::Minimum, 2}, {"Max", Operation::Maximum, 2},
    {"Lerp", Operation::Lerp, 3}, {"Clamp", Operation::Clamp, 3}, {"Select", Operation::Select, 3}
};

struct Term
{
    const Operator* op = nullptr;
    std::array<uint32_t,3> inputs{};
    Data value;
    enum class Visit { New, Active, Done } visit = Visit::New;
    bool evaluated = false;
};

Type ResultType(const Term& term, const std::array<Data,3>& in, const std::string& where)
{
    const Type a = in[0].type, b = in[1].type, c = in[2].type;
    switch (term.op->code)
    {
    case Operation::Select:
        if (a == Type::Bool && b == c) return b;
        break;
    case Operation::Multiply:
        if (a == Type::Float && b >= Type::Float) return b;
        if (a >= Type::Float && b == Type::Float) return a;
        if (a == b && a >= Type::Float) return a;
        break;
    case Operation::Lerp:
        if (a == b && a >= Type::Float && c == Type::Float) return a;
        break;
    case Operation::Clamp:
        if (a == b && b == c && a >= Type::Float) return a;
        break;
    default:
        if (a == b && a >= Type::Float) return a;
    }
    Fail(where + " incompatible inputs for " + term.op->name);
}

void Evaluate(Term& term, const std::array<Data,3>& in, const std::string& where)
{
    for (unsigned lane=0; lane<term.value.Width(); ++lane)
    {
        const auto at = [&](size_t i){ return in[i].lanes[in[i].Width() == 1 ? 0 : lane]; };
        const double a = at(0), b = at(1), c = at(2);
        double& dst = term.value.lanes[lane];
        switch (term.op->code)
        {
        case Operation::Add: dst = a + b; break;
        case Operation::Subtract: dst = a - b; break;
        case Operation::Multiply: dst = a * b; break;
        case Operation::Divide:
            if (b == 0) Fail(where + " division by zero");
            dst = a / b; break;
        case Operation::Minimum: dst = std::min(a, b); break;
        case Operation::Maximum: dst = std::max(a, b); break;
        case Operation::Lerp: dst = a + (b - a) * c; break;
        case Operation::Clamp:
            if (b > c) Fail(where + " reversed Clamp interval");
            dst = std::clamp(a, b, c); break;
        case Operation::Select: dst = a != 0 ? b : c; break;
        }
        if (!std::isfinite(dst) || std::abs(dst) > std::numeric_limits<float>::max())
            Fail(where + " non-finite result");
    }
}

Value& ResolveField(Nodes& nodes, uint32_t id, const std::string& path)
{
    const auto found = nodes.find(id);
    const auto where = "node " + std::to_string(id) + path;
    if (found == nodes.end()) Fail(where + " missing target");
    // 禁止穿越其他节点，数组项由其自身的 nodeId 寻址。
    const auto tokens = Vans::SplitSerializedPointer(path);
    if (path.empty() || path[0] != '/' || tokens.empty() ||
        path.find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos ||
        tokens.front() == "initialize" || tokens.front() == "update" || tokens.front() == "outputs" ||
        tokens.front() == "nodeId") Fail(where + " invalid input path");
    Value* value = found->second;
    for (const auto& token : tokens)
    {
        if (value->kind == Kind::Array) Fail(where + " cannot address unstable array indices");
        value = Vans::FindObjectField(*value, token);
        if (!value) Fail(where + " unknown input");
    }
    return *value;
}
}

VansParticleGraphProgram::Value VansParticleGraphProgram::Catalog()
{
    Value types = Value::Array({}), operators = Value::Array({});
    for (const char* type : Types) types.arrayItems.push_back(Value::String(type));
    for (const auto& op : Operators)
        operators.arrayItems.push_back(Value::Object({{"name",Value::String(op.name)},{"arity",Value::Int(op.arity)}}));
    return Value::Object({{"types",std::move(types)}, {"operators",std::move(operators)}});
}

std::shared_ptr<const VansParticleGraphProgram> VansParticleGraphProgram::Compile(
    const Value& graph, Value& definition)
{
    auto program = std::make_shared<VansParticleGraphProgram>();
    auto nodes = IndexNodes(definition);
    const auto& parameters = Array(graph, "parameters");
    const auto& expressions = Array(graph, "expressions");
    const auto& bindings = Array(graph, "bindings");
    if (expressions.size() > 512 || parameters.size() > 256 || bindings.size() > 4096)
        Fail("exceeds 256 parameters, 512 expressions or 4096 bindings");
    std::unordered_map<uint32_t,Term> terms;
    std::unordered_set<std::string> names;
    const auto declare = [&](const Value& item) -> Term&
    {
        const auto id = Id(Required(item, "id"));
        const auto inserted = terms.try_emplace(id);
        if (!inserted.second || nodes.count(id)) Fail("duplicate node " + std::to_string(id));
        return inserted.first->second;
    };
    for (const auto& parameter : parameters)
    {
        auto& term = declare(parameter);
        const auto name = Vans::ReadSerializedStringField(parameter, "name");
        const auto type = Vans::ReadSerializedStringField(parameter, "type");
        if (name.empty() || name.size() > 128 || !names.insert(name).second)
            Fail("invalid or duplicate parameter name '" + name + "'");
        const auto it = std::find(Types.begin(), Types.end(), type);
        if (it == Types.end()) Fail("parameter " + name + " has unknown type " + type);
        term.value = ReadData(Type(it - Types.begin()), Required(parameter, "value"), name);
        term.visit = Term::Visit::Done;
        term.evaluated = true;
    }
    for (const auto& expression : expressions)
    {
        auto& term = declare(expression);
        const auto name = Vans::ReadSerializedStringField(expression, "op");
        for (const auto& op : Operators) if (name == op.name) term.op = &op;
        if (!term.op) Fail("unknown operator " + name);
        const auto& inputs = Array(expression, "inputs");
        if (inputs.size() != term.op->arity) Fail(name + " expects " + std::to_string(term.op->arity) + " inputs");
        for (size_t i=0;i<inputs.size();++i) term.inputs[i] = Id(inputs[i]);
    }

    // 所有节点均验证类型和无环性，仅沿有效消费者的依赖求值，同一项只计算一次。
    std::function<Data(uint32_t,bool,unsigned)> resolve = [&](uint32_t id, bool execute, unsigned depth) -> Data
    {
        const auto it = terms.find(id);
        if (it == terms.end()) Fail("unknown source node " + std::to_string(id));
        auto& term = it->second;
        if (term.evaluated || (!execute && term.visit == Term::Visit::Done)) return term.value;
        const auto where = "expression " + std::to_string(id);
        if (term.visit == Term::Visit::Active) Fail(where + " cycle");
        if (depth >= 64) Fail(where + " nesting exceeds 64");
        term.visit = Term::Visit::Active;
        std::array<Data,3> inputs{};
        for (size_t i=0;i<term.op->arity;++i)
        {
            // Select 的两侧都参与类型和环检查，只有选中侧执行可能失败的数学运算。
            const bool active = term.op->code!=Operation::Select || i==0 ||
                                i==(inputs[0].lanes[0]!=0 ? 1u : 2u);
            inputs[i]=resolve(term.inputs[i],execute && active,depth+1);
        }
        term.value.type = ResultType(term, inputs, where);
        term.visit = Term::Visit::Done;
        if (execute)
        {
            Evaluate(term, inputs, where);
            term.evaluated = true;
            ++program->m_ExpressionCount;
        }
        return term.value;
    };
    for (const auto& expression : expressions) resolve(Id(Required(expression, "id")), false, 0);
    std::unordered_set<Value*> written;
    for (const auto& binding : bindings)
    {
        const auto target = Id(Required(binding, "target"));
        const auto path = Vans::ReadSerializedStringField(binding, "path");
        const auto source = Id(Required(binding, "source"));
        auto& field = ResolveField(nodes, target, path);
        const auto where = "node " + std::to_string(target) + path;
        if (!written.insert(&field).second) Fail(where + " has multiple writers");
        const auto input = InputType(field, where);
        const auto result = resolve(source, true, 0);
        if (input != result.type) Fail(where + " expects " + Types[unsigned(input)] +
            " but source " + std::to_string(source) + " produces " + Types[unsigned(result.type)]);
        program->m_Inputs.push_back({target, path, std::move(field)});
        field = result.Encode();
    }
    if (const auto* layout = Vans::FindObjectField(graph, "layout"))
    {
        if (layout->kind != Kind::Array) Fail("layout must be an array");
        std::unordered_set<uint32_t> positions;
        for (const auto& item : layout->arrayItems)
        {
            const auto id = Id(Required(item, "id"));
            if ((!nodes.count(id) && !terms.count(id)) || !positions.insert(id).second)
                Fail("invalid layout node " + std::to_string(id));
            for (const char* axis : {"x","y"})
                if (std::abs(Number(Required(item, axis), "layout")) > 1.e6) Fail("layout coordinate out of bounds");
        }
    }
    program->m_Source = graph;
    return program;
}

void VansParticleGraphProgram::RestoreSource(Value& definition) const
{
    auto nodes = IndexNodes(definition);
    for (const auto& input : m_Inputs)
        ResolveField(nodes, input.node, input.field) = input.authored;
    Vans::SetSerializedObjectField(definition, "graph", m_Source);
}
}
