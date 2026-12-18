#include "VansUICompiler.h"

#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>

namespace VansRuntime
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        constexpr std::string_view presentation = "http://schemas.microsoft.com/winfx/2006/xaml/presentation";
        constexpr std::string_view xaml = "http://schemas.microsoft.com/winfx/2006/xaml";
        constexpr std::string_view systemTypes = "clr-namespace:System;assembly=mscorlib";
        constexpr std::string_view forest = "urn:forest:ui:2";

        std::string Utf8(const WCHAR* data, UINT count)
        {
            if (!data || !count) return {};
            const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data, count, nullptr, 0, nullptr, nullptr);
            if (size <= 0) return {};
            std::string value(size, '\0');
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data, count, value.data(), size, nullptr, nullptr);
            return value;
        }

        struct VansUIXmlReader
        {
            ComPtr<IXmlReader> xml;

            std::string LocalName() const
            {
                const WCHAR* data = nullptr;
                UINT count = 0;
                xml->GetLocalName(&data, &count);
                return Utf8(data, count);
            }

            std::string Namespace() const
            {
                const WCHAR* data = nullptr;
                UINT count = 0;
                xml->GetNamespaceUri(&data, &count);
                return Utf8(data, count);
            }

            std::string Value() const
            {
                const WCHAR* data = nullptr;
                UINT count = 0;
                xml->GetValue(&data, &count);
                return Utf8(data, count);
            }

            std::string Diagnostic(const std::string& message) const
            {
                UINT line = 0, column = 0;
                xml->GetLineNumber(&line);
                xml->GetLinePosition(&column);
                return "UI XML " + std::to_string(line) + ":" + std::to_string(column) + " " + message;
            }
        };
    }

    bool VansUICompiler::Compile(std::string_view source, VansUIBlueprint& result, std::string& error)
    {
        error.clear();
        if (source.empty() || source.size() > VansUIBlueprint::MaxBytes)
        {
            error = "UI XML source size outside limits";
            return false;
        }
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(source.data()), static_cast<UINT>(source.size())));
        VansUIXmlReader reader;
        auto& xml = reader.xml;
        if (!stream || FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(xml.GetAddressOf()), nullptr))
            || FAILED(xml->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit))
            || FAILED(xml->SetProperty(XmlReaderProperty_MaxElementDepth, VansUIBlueprint::MaxDepth))
            || FAILED(xml->SetInput(stream.Get())))
        {
            error = "Cannot initialize UI XML reader";
            return false;
        }

        VansUIBlueprint candidate;
        std::vector<std::uint32_t> parents;
        auto fail = [&](const std::string& message) { error = reader.Diagnostic(message); return false; };
        XmlNodeType type{};
        HRESULT hr;
        while ((hr = xml->Read(&type)) == S_OK)
        {
            if (type == XmlNodeType_EndElement)
            {
                if (parents.empty()) return fail("Unexpected end element");
                parents.pop_back();
                continue;
            }
            if (type == XmlNodeType_Text || type == XmlNodeType_CDATA)
            {
                if (parents.empty()) return fail("Text outside root");
                candidate.nodes[parents.back()].text += reader.Value();
                continue;
            }
            if (type == XmlNodeType_Comment || type == XmlNodeType_Whitespace ||
                type == XmlNodeType_XmlDeclaration) continue;
            if (type != XmlNodeType_Element) return fail("Unsupported XML instruction");
            if (candidate.nodes.size() >= VansUIBlueprint::MaxNodes) return fail("Too many nodes");
            const std::string tag = reader.LocalName();
            const std::string ns = reader.Namespace();
            VansUIRecord node;
            node.kind = VansUIBlueprint::ParseKind(tag);
            if (node.kind == VansUIKind::Count ||
                (ns != presentation && ns != forest && !(ns == systemTypes && tag == "Double")))
                return fail("Unsupported element {" + ns + "}" + tag);
            if (!parents.empty()) node.parent = parents.back();
            xml->GetLineNumber(&node.line);
            xml->GetLinePosition(&node.column);
            const bool empty = xml->IsEmptyElement() != FALSE;
            HRESULT attribute = xml->MoveToFirstAttribute();
            while (attribute == S_OK)
            {
                if (!xml->IsDefault())
                {
                    const std::string attrNs = reader.Namespace();
                    if (attrNs != "http://www.w3.org/2000/xmlns/")
                    {
                        const std::string name = reader.LocalName();
                        if (!attrNs.empty() && attrNs != forest &&
                            !(attrNs == xaml && (name == "Name" || name == "Key")))
                            return fail("Unsupported attribute namespace on " + name);
                        if (node.attributes.size() >= VansUIBlueprint::MaxAttributes)
                            return fail("Too many attributes");
                        node.attributes.push_back({name, reader.Value()});
                    }
                }
                attribute = xml->MoveToNextAttribute();
            }
            if (FAILED(attribute)) return fail("Cannot read attributes");
            xml->MoveToElement();
            if (!empty) parents.push_back(static_cast<std::uint32_t>(candidate.nodes.size()));
            candidate.nodes.push_back(std::move(node));
        }
        if (hr != S_FALSE || !parents.empty())
            return fail("Invalid XML (HRESULT " + std::to_string(static_cast<unsigned long>(hr)) + ")");
        if (!candidate.Link(error)) return false;
        result = std::move(candidate);
        return true;
    }
}
