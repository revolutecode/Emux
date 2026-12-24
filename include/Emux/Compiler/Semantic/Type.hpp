#pragma once

#include <cstdint>
#include <string>
#include <memory>
#include <algorithm>
#include <optional>
#include <vector>

#include "Emux/Compiler/SourceLocation.hpp"

namespace Emux
{

enum class TypeKind
{
    Invalid,
    Void,
    Unsigned,
    Signed,
    Float,
    // Ponto fixo q<bits>.<scale>: inteiro escalado por 2^scale.
    Fixed,
    Array,
    Buffer,
    Pointer,
    // Ponteiro para funcao: ^(args) retorno. SubType e o tipo de retorno;
    // ParamTypes guarda os tipos dos parametros.
    FunctionPointer,
    // Nome nominal (using): a representacao e a do subtipo, mas o tipo e
    // distinto de qualquer outro com a mesma forma. E a base da restricao.
    Nominal,
    // Tipo diferido (using com largura nao inferida): sera resolvido no
    // ponto de uso (ex.: T == Integer, typeof(expr), i(auto), u(auto)).
    Deferred,
    // Tipo atomico atomic<T>: o SubType guarda o tipo subjacente (T).
    Atomic,
    // Tipo future<T>: ponteiro para estado de thread/async. SubType guarda T.
    Future
};

struct Type
{
    TypeKind Kind = TypeKind::Invalid;
    std::uint32_t Bits = 0;
    // Bits fracionarios de um tipo de ponto fixo (0 nos restantes).
    union {
        std::uint32_t Scale = 0;
        std::uint32_t ElementCount;
    };
    // Subtipo de um ponteiro (pointee) ou tipo base de um using.
    std::shared_ptr<Type> SubType = nullptr;
    // Numero de elementos quando Buffer e um array tipado; 0 para blocos cru.
    
    // Tipos dos parametros quando Kind == FunctionPointer.
    std::vector<Type> ParamTypes;

    // Nome canonico do using (ex: "main::byte") ou nome do parametro de
    // template (ex: "T" em 'func Foo[T](x: T) T'). Vazio em tipos anonimos
    // e em tipos concretos que nao sao using nem template param.
    std::string Name;

    // Localizacao da ocorrencia textual quando Kind == Deferred e a
    // expressao e i(auto)/u(auto)/etc. Serve como ID unico da variavel
    // de inferencia (uma ocorrencia textual = um SourceLocation).
    std::optional<SourceLocation> DeferredLoc;

    Type() = default;

    Type(TypeKind kind, std::uint32_t bits = 0)
        : Kind(kind), Bits(bits)
    {
    }

    Type(TypeKind kind, std::uint32_t bits, const Type& subType)
        : Kind(kind), Bits(bits), SubType(std::make_shared<Type>(subType))
    {
    }

    // Fábricas estáticas
    static Type MakeVoid()
    {
        return Type(TypeKind::Void, 0);
    }

    static Type MakeUnsigned(std::uint32_t bits)
    {
        return Type(TypeKind::Unsigned, bits);
    }

    static Type MakeSigned(std::uint32_t bits)
    {
        return Type(TypeKind::Signed, bits);
    }

    static Type MakeFloat(std::uint32_t bits = 32)
    {
        return Type(TypeKind::Float, bits);
    }

    static Type MakeFixed(std::uint32_t bits, std::uint32_t scale)
    {
        Type type(TypeKind::Fixed, bits);
        type.Scale = scale;
        return type;
    }

    static Type MakeBuffer(std::uint32_t bits)
    {
        return Type(TypeKind::Buffer, bits);
    }

    static Type MakeArray(const Type& element, std::uint32_t count)
    {
        const std::uint32_t elementBits = element.GetByteSize() * 8;
        Type t(TypeKind::Array, elementBits * count);
        t.SubType = std::make_shared<Type>(element);
        t.ElementCount = count;
        return t;
    }

    // Texto unico para o sufixo de simbolos de funcoes genericas. Codifica a
    // estrutura (ponteiro, array, bloco cru, using) sem depender de nomes
    // ambiguos: '::' vira '_1' e '_' vira '_0' nos nomes nominais.
    std::string Mangle() const
    {
        switch (Kind)
        {
            case TypeKind::Invalid:
                return "x";
            case TypeKind::Void:
                return "v";
            case TypeKind::Unsigned:
                return "u" + std::to_string(Bits);
            case TypeKind::Signed:
                return "i" + std::to_string(Bits);
            case TypeKind::Float:
                return "f" + std::to_string(Bits);
            case TypeKind::Fixed:
                return "q" + std::to_string(Bits) + "s" + std::to_string(Scale);
            case TypeKind::Buffer:
                return "b" + std::to_string(Bits);
            case TypeKind::Array:
                return "a" + std::to_string(ElementCount) + "_" +
                    (SubType && SubType->IsValid() ? SubType->Mangle() : std::string("v"));
            case TypeKind::Pointer:
                return "p" + (SubType && SubType->IsValid() ? SubType->Mangle() : std::string("v"));
            case TypeKind::FunctionPointer:
            {
                std::string m = "f";
                for (const auto& p : ParamTypes)
                    m += p.Mangle() + "_";
                m += (SubType && SubType->IsValid() ? SubType->Mangle() : std::string("v"));
                return m;
            }
            case TypeKind::Nominal:
            {
                std::string escaped;
                escaped.reserve(Name.size());
                for (const char c : Name)
                {
                    if (c == '_') escaped += "_0";
                    else if (c == ':') escaped += "_1";
                    else escaped += c;
                }
                return "n" + escaped;
            }
            case TypeKind::Deferred:
                if (DeferredLoc.has_value())
                {
                    // Usa a localizacao como identificador unico da ocorrencia
                    const auto& loc = *DeferredLoc;
                    return "d" + loc.File + std::to_string(loc.Line) +
                           std::to_string(loc.Column) + std::to_string(loc.Offset);
                }
                return "d"; // tipo diferido: nao gera simbolo concreto
            case TypeKind::Atomic:
                return "t" + (SubType && SubType->IsValid() ? SubType->Mangle() : std::string("v"));
            case TypeKind::Future:
                return "F" + (SubType && SubType->IsValid() ? SubType->Mangle() : std::string("v"));
        }

        return "x";
    }

    static Type MakePointer(const Type& pointee, std::uint32_t ptrBits = 64)
    {
        return Type(TypeKind::Pointer, ptrBits, pointee);
    }

    static Type MakeFunctionPointer(
        const Type& returnType,
        const std::vector<Type>& paramTypes,
        std::uint32_t ptrBits = 64
    )
    {
        Type t(TypeKind::FunctionPointer, ptrBits, returnType);
        t.ParamTypes = paramTypes;
        return t;
    }

    static Type MakeNominal(std::string name, const Type& underlying)
    {
        Type type(TypeKind::Nominal, underlying.Bits, underlying);
        type.Name = std::move(name);
        return type;
    }

    static Type MakeDeferred(std::string_view exprText,
                             std::optional<SourceLocation> loc = std::nullopt)
    {
        Type type(TypeKind::Deferred, 0);
        type.Name = std::string(exprText);
        type.DeferredLoc = loc;
        return type;
    }

    static Type MakeAtomic(const Type& valueType)
    {
        Type type(TypeKind::Atomic, valueType.Bits, valueType);
        return type;
    }

    static Type MakeFuture(const Type& valueType, std::uint32_t ptrBits = 64)
    {
        Type type(TypeKind::Future, ptrBits, valueType);
        return type;
    }

    static Type MakeInvalid()
    {
        return Type(TypeKind::Invalid, 0);
    }

    // Forma estrutural do tipo, sem identidade nominal. A Exir e as regras de
    // semelhanca usam esta representacao; a restricao vive apenas no Name.
    Type Representation() const
    {
        if (!IsValid())
        {
            return MakeInvalid();
        }

        if (Kind == TypeKind::Nominal)
        {
            return SubType ? SubType->Representation() : MakeInvalid();
        }

        if (Kind == TypeKind::Pointer && SubType)
        {
            return MakePointer(SubType->Representation(), Bits);
        }

        if (Kind == TypeKind::FunctionPointer)
        {
            std::vector<Type> params;
            params.reserve(ParamTypes.size());
            for (const Type& param : ParamTypes)
            {
                params.push_back(param.Representation());
            }
            const Type returnType = (SubType && SubType->IsValid())
                ? SubType->Representation()
                : MakeVoid();
            return MakeFunctionPointer(returnType, params, Bits ? Bits : 64);
        }

        if (Kind == TypeKind::Array)
        {
            return MakeArray(SubType->Representation(), ElementCount);
        }

        if (Kind == TypeKind::Deferred)
        {
            // Tipo diferido nao tem representacao estrutural ate ser unificado
            // no ponto de uso.
            return MakeInvalid();
        }

        if (Kind == TypeKind::Atomic)
        {
            // atomic<T> representa-se como o tipo subjacente T para efeitos
            // de layout e tamanho; a atomicidade e uma propriedade de acesso.
            return SubType ? SubType->Representation() : MakeInvalid();
        }

        if (Kind == TypeKind::Future)
        {
            // future<T> representa-se como ponteiro (handle) para estado.
            return MakePointer(SubType ? SubType->Representation() : MakeVoid(), Bits ? Bits : 64);
        }

        return *this;
    }

    // Tipo imediato de um using (nullptr se nao for nominal).
    std::shared_ptr<Type> Underlying() const
    {
        return Kind == TypeKind::Nominal ? SubType : nullptr;
    }

    // Pointee de um ponteiro, atravessando o using que o embrulha.
    std::shared_ptr<Type> Pointee() const
    {
        const Type* type = this;
        while (type->Kind == TypeKind::Nominal && type->SubType &&
               type->SubType->IsValid())
        {
            type = type->SubType.get();
        }

        return type->Kind == TypeKind::Pointer ? type->SubType : nullptr;
    }

    // Consultas de propriedades do tipo
    bool IsValid() const { return Kind != TypeKind::Invalid; }
    bool IsNominal() const { return Kind == TypeKind::Nominal; }
    bool IsVoid() const { return Representation().Kind == TypeKind::Void; }
    bool IsUnsigned() const { return Representation().Kind == TypeKind::Unsigned; }
    bool IsSigned() const { return Representation().Kind == TypeKind::Signed; }
    bool IsInteger() const
    {
        const TypeKind kind = Representation().Kind;
        return kind == TypeKind::Signed || kind == TypeKind::Unsigned;
    }
    bool IsFloat() const { return Representation().Kind == TypeKind::Float; }
    bool IsFixed() const { return Representation().Kind == TypeKind::Fixed; }
    bool IsArray() const { return Representation().Kind == TypeKind::Array; }
    bool IsBuffer() const { return Representation().Kind == TypeKind::Buffer; }
    bool IsPointer() const { return Representation().Kind == TypeKind::Pointer; }
    bool IsFunctionPointer() const { return Representation().Kind == TypeKind::FunctionPointer; }
    bool IsNumeric() const { return IsInteger() || IsFloat() || IsFixed(); }
    bool IsDeferred() const { return Kind == TypeKind::Deferred; }
    bool IsAtomic() const { return Kind == TypeKind::Atomic; }
    bool IsFuture() const { return Kind == TypeKind::Future; }

    std::uint32_t GetByteSize() const
    {
        return (Bits + 7) / 8;
    }

    // --- Formato de um float fN -------------------------------------------
    // sinal de 1 bit, E bits de expoente e P bits de mantissa (P inclui o bit
    // implicito, logo P = Bits - E). f16, f32 e f64 seguem a IEEE 754; as
    // restantes larguras usam o menor expoente que evita estouro de indice
    // nos tamanhos grandes e e limitado a 32 bits.
    static std::uint32_t CeilLog2(std::uint32_t value)
    {
        std::uint32_t result = 0;
        std::uint32_t power = 1;

        while (power < value)
        {
            power <<= 1;
            ++result;
        }

        return result;
    }

    std::uint32_t FloatExponentBits() const
    {
        if (Bits <= 16) return 5;
        if (Bits <= 32) return 8;

        const std::uint32_t exponent = 4 * CeilLog2(Bits) - 13;
        return std::min<std::uint32_t>(exponent, 32);
    }

    // Bits de mantissa armazenados (sem o bit implicito).
    std::uint32_t FloatMantissaBits() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return Bits > exponent + 1 ? Bits - exponent - 1 : 0;
    }

    // Bits significativos totais (com o bit implicito).
    std::uint32_t FloatSignificandBits() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return Bits > exponent ? Bits - exponent : 0;
    }

    std::uint32_t FloatBias() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return (std::uint32_t(1) << (exponent - 1)) - 1;
    }

    // Texto para a Exir: sempre a representacao estrutural.
    std::string ToString() const
    {
        switch (Kind)
        {
            case TypeKind::Void:
                return "void";
            case TypeKind::Unsigned:
                return "u" + std::to_string(Bits);
            case TypeKind::Signed:
                return "i" + std::to_string(Bits);
            case TypeKind::Float:
                return "f" + std::to_string(Bits);
            case TypeKind::Fixed:
                return "q" + std::to_string(Bits) + "." + std::to_string(Scale);
            case TypeKind::Buffer:
                
                return "b" + std::to_string(Bits);
            case TypeKind::Array:
                // No Exir um array e apenas um buffer bN; o tipo do elemento e
                // resolvido apenas no frontend (parser/semantico).
                return "b" + std::to_string(Bits);
            case TypeKind::Pointer:
                return (SubType && SubType->IsValid() ? SubType->ToString() : std::string("void")) + "*";
            case TypeKind::FunctionPointer:
            {
                std::string s = "^(";
                for (std::size_t i = 0; i < ParamTypes.size(); ++i)
                {
                    if (i) s += ", ";
                    s += ParamTypes[i].ToString();
                }
                s += ")";
                s += (SubType && SubType->IsValid() ? SubType->ToString() : std::string("void"));
                return s;
            }
            case TypeKind::Nominal:
                if (!SubType || SubType->Kind == TypeKind::Invalid)
                {
                    // Parametro de template ainda nao resolvido: mostra o nome.
                    return Name.empty() ? "invalid" : Name;
                }
                return SubType->ToString();
            case TypeKind::Deferred:
                return Name.empty() ? "deferred" : Name;
            case TypeKind::Atomic:
                return "atomic<" + (SubType && SubType->IsValid() ? SubType->ToString() : std::string("invalid")) + ">";
            case TypeKind::Future:
                return "future<" + (SubType && SubType->IsValid() ? SubType->ToString() : std::string("invalid")) + ">";
            default:
                return "invalid";
        }
    }

    // Texto para diagnosticos: mostra o nome do using quando existe.
    std::string DisplayName() const
    {
        if (Kind == TypeKind::Nominal)
        {
            const auto separator = Name.rfind("::");
            return separator == std::string::npos ? Name : Name.substr(separator + 2);
        }

        if (Kind == TypeKind::Pointer)
        {
            return (SubType && SubType->IsValid() ? SubType->DisplayName() : std::string("void")) + "*";
        }

        if (Kind == TypeKind::FunctionPointer)
        {
            std::string s = "^(";
            for (std::size_t i = 0; i < ParamTypes.size(); ++i)
            {
                if (i) s += ", ";
                s += ParamTypes[i].DisplayName();
            }
            s += ") ";
            s += (SubType && SubType->IsValid() ? SubType->DisplayName() : std::string("void"));
            return s;
        }

        if (Kind == TypeKind::Atomic)
        {
            return "atomic<" + (SubType && SubType->IsValid() ? SubType->DisplayName() : std::string("invalid")) + ">";
        }

        if (Kind == TypeKind::Future)
        {
            return "future<" + (SubType && SubType->IsValid() ? SubType->DisplayName() : std::string("invalid")) + ">";
        }

        return ToString();
    }

    bool operator==(const Type& other) const
    {
        // Tipos diferidos so sao iguais se tiverem a mesma localizacao
        // de ocorrencia (mesma variavel de inferencia por ponto de uso).
        if (Kind == TypeKind::Deferred || other.Kind == TypeKind::Deferred)
        {
            if (Kind != other.Kind) return false;
            if (!DeferredLoc.has_value() || !other.DeferredLoc.has_value())
                return Name == other.Name;
            return *DeferredLoc == *other.DeferredLoc;
        }

        // Usings restritos so sao iguais entre si quando partilham o nome.
        if (Kind == TypeKind::Nominal || other.Kind == TypeKind::Nominal)
        {
            return Kind == other.Kind && Name == other.Name;
        }

        if (Kind != other.Kind || Bits != other.Bits || Scale != other.Scale) return false;

        if (Kind == TypeKind::FunctionPointer)
        {
            if (ParamTypes.size() != other.ParamTypes.size()) return false;
            for (std::size_t i = 0; i < ParamTypes.size(); ++i)
                if (ParamTypes[i] != other.ParamTypes[i]) return false;
            if (SubType && other.SubType) return *SubType == *other.SubType;
            return SubType == other.SubType;
        }

        if (Kind == TypeKind::Pointer || Kind == TypeKind::Array)
        {
            if (SubType && other.SubType) return *SubType == *other.SubType;
            return SubType == other.SubType;
        }

        if (Kind == TypeKind::Atomic)
        {
            if (SubType && other.SubType) return *SubType == *other.SubType;
            return SubType == other.SubType;
        }

        if (Kind == TypeKind::Future)
        {
            if (SubType && other.SubType) return *SubType == *other.SubType;
            return SubType == other.SubType;
        }

        return true;
    }

    bool operator!=(const Type& other) const
    {
        return !(*this == other);
    }

    // Verifica compatibilidade de atribuição
    bool CanAssignFrom(const Type& from) const
    {
        if (!IsValid() || !from.IsValid()) return false;
        if (*this == from) return true;

        // Restricao: um using restrito converte diretamente com o seu tipo
        // base e com usings encadeados, mas nao com outro using distinto.
        if (Kind == TypeKind::Nominal)
        {
            if (!SubType || SubType->Kind == TypeKind::Invalid) return false;

            if (from.Kind == TypeKind::Nominal)
            {
                return *SubType == from ||
                    (from.SubType && from.SubType->IsValid() &&
                     *from.SubType == *this);
            }

            return SubType->CanAssignFrom(from);
        }

        if (from.Kind == TypeKind::Nominal)
        {
            return from.SubType && from.SubType->IsValid() &&
                CanAssignFrom(*from.SubType);
        }

        // Um bloco b converte para um ponteiro T* quando a regiao tem pelo
        // menos sizeof(T) bytes; o ponteiro aponta para o primeiro byte.
        if (IsPointer() && from.IsBuffer())
        {
            const std::shared_ptr<Type> pointee = Pointee();
            const std::uint32_t required =
                (pointee && !pointee->IsVoid()) ? pointee->GetByteSize() : 1;
            return from.GetByteSize() >= required;
        }

        // atomic<T> e T sao compatíveis entre si em atribuicao: a leitura e a
        // escrita atraves de um tipo atomico sao implicitamente atomicas.
        if (IsAtomic() && from.IsAtomic())
        {
            if (SubType && from.SubType) return *SubType == *from.SubType;
            return SubType == from.SubType;
        }
        if (IsAtomic() && SubType && *SubType == from) return true;
        if (from.IsAtomic() && from.SubType && *this == *from.SubType) return true;

        // future<T> e T sao compatíveis entre si em atribuicao: future handle e ponteiro.
        if (IsFuture() && from.IsFuture())
        {
            if (SubType && from.SubType) return *SubType == *from.SubType;
            return SubType == from.SubType;
        }
        if (IsFuture() && SubType && SubType->IsPointer() && from.IsPointer())
        {
            return SubType->CanAssignFrom(from);
        }
        if (from.IsFuture() && from.SubType && from.SubType->IsPointer() && IsPointer())
        {
            return CanAssignFrom(*from.SubType);
        }

        // Bloco ou array para bloco: a copia exige que a origem caiba no destino.
        if (IsBuffer() && (from.IsBuffer() || from.IsArray()))
        {
            return Bits >= from.Bits;
        }

        // Array para ponteiro
        if (IsPointer() && from.IsArray())
        {
            if (SubType && SubType->IsValid() && from.SubType && from.SubType->IsValid())
                return *SubType == *from.SubType;
            return SubType == from.SubType;
        }

        // Ponteiros: mesmo ponteiro, void* com qualquer ponteiro, ou um
        // inteiro do mesmo tamanho (endereço/nulo).
        if (IsPointer() && from.IsPointer())
        {
            if (Bits != from.Bits) return false;
            if (SubType && SubType->IsValid() && SubType->IsVoid()) return true;
            if (from.SubType && from.SubType->IsValid() && from.SubType->IsVoid()) return true;
            return false;
        }

        // Ponteiros para funcao: mesma assinatura (parametros + retorno).
        if (IsFunctionPointer() && from.IsFunctionPointer())
        {
            if (ParamTypes.size() != from.ParamTypes.size()) return false;
            for (std::size_t i = 0; i < ParamTypes.size(); ++i)
                if (ParamTypes[i] != from.ParamTypes[i]) return false;
            if (SubType && from.SubType) return *SubType == *from.SubType;
            return SubType == from.SubType;
        }

        if (IsPointer() && from.IsInteger())
        {
            // Inteiro para ponteiro exige cast explicito (inclusive o nulo).
            return false;
        }

        if (IsInteger() && from.IsPointer())
        {
            // Ponteiro para inteiro exige cast explicito (ex: reinterpret_cast).
            return false;
        }

        // Inteiros podem ser atribuidos entre si se o destino tiver capacidade
        // suficiente. Mudancas de sinal na mesma largura sao diagnosticadas
        // pelo SemanticAnalyzer (erro, exceto constantes que caibam no alvo).
        if (IsInteger() && from.IsInteger())
        {
            return Bits >= from.Bits;
        }

        // Floats entre si
        if (IsFloat() && from.IsFloat())
        {
            return Bits >= from.Bits;
        }

        // Implicitamente, o float tem de guardar sem arredondamento todos os
        // bits significativos da origem; caso contrario exige static_cast.
        if (IsFloat() && (from.IsInteger() || from.IsFixed()))
        {
            return FloatSignificandBits() >= from.Bits;
        }

        // Rescalar um ponto fixo altera o valor: exige static_cast.
        if (IsFixed() && from.IsFixed())
        {
            return Scale == from.Scale && Bits >= from.Bits;
        }

        // Um inteiro cabe num ponto fixo se houver espaco para a parte
        // inteira alem da parte fracionaria.
        if (IsFixed() && from.IsInteger())
        {
            return std::uint64_t(Bits) >= std::uint64_t(from.Bits) + Scale;
        }

        return false;
    }

    // Calcula o tipo comum entre dois operandos para expressões binárias
    Type GetCommonType(const Type& other) const
    {
        if (!IsValid() || !other.IsValid()) return MakeInvalid();
        if (*this == other) return *this;

        // Usings distintos nao se misturam implicitamente: a aritmetica
        // acontece na representacao estrutural.
        const Type left = Representation();
        const Type right = other.Representation();

        if (!left.IsValid() || !right.IsValid()) return MakeInvalid();
        if (left == right) return left;

        // Com um float envolvido o resultado e float com largura que cobre os
        // dois operandos (o float precisa de ser multiplo de 8 e >= 16).
        if (left.IsFloat() || right.IsFloat())
        {
            std::uint32_t bits = std::max(left.Bits, right.Bits);
            bits = std::max<std::uint32_t>(bits, 16);
            bits = (bits + 7) / 8 * 8;
            return MakeFloat(bits);
        }

        // Ponto fixo exige a mesma escala nos dois lados: somar valores com
        // escalas diferentes seria um erro silencioso.
        if (left.IsFixed() || right.IsFixed())
        {
            const Type& fixedType = left.IsFixed() ? left : right;
            const Type& otherType = left.IsFixed() ? right : left;

            if (otherType.IsFixed())
            {
                if (fixedType.Scale != otherType.Scale) return MakeInvalid();
                return MakeFixed(std::max(fixedType.Bits, otherType.Bits), fixedType.Scale);
            }

            const std::uint64_t bits = std::max<std::uint64_t>(
                fixedType.Bits,
                std::uint64_t(otherType.Bits) + fixedType.Scale
            );

            return MakeFixed(
                static_cast<std::uint32_t>(std::min<std::uint64_t>(bits, 65536)),
                fixedType.Scale
            );
        }

        if (left.IsInteger() && right.IsInteger())
        {
            std::uint32_t commonBits = std::max(left.Bits, right.Bits);
            // Se um deles for signed, o resultado promove para signed
            if (left.IsSigned() || right.IsSigned())
            {
                return MakeSigned(commonBits);
            }
            return MakeUnsigned(commonBits);
        }

        return left;
    }
};

}
