#pragma once
#include "script_composition.hpp"

namespace script_lifecycle {
using namespace script_composition;
inline constexpr uint32_t identifier(std::string_view name) {
    uint32_t value=0x4b9ace2f;
    for(const unsigned char c:name)value=(value^c)*0x1000193;
    return value*0x1000193;
}
// The engine exposes these two void extension points around Zombies startup.
// A compiler's empty implementation contributes no startup work. It must not
// hide the selected providers' implementation on the other side of the wire.
// This policy is for engine extension points, not arbitrary no-op functions.
inline bool extension_point(std::string_view name,Symbol symbol) {
    return (name=="scripts/zm/_zm_ffotd.gsc" || name=="scripts/zm/_zm_ffotd.csc") &&
        symbol.first==identifier("zm_ffotd") &&
        (symbol.second==identifier("main_start") || symbol.second==identifier("main_end"));
}
inline bool empty(const Script& script,const Export& e) {
    return !e.params && !e.flags && e.end>=e.begin+4 &&
        opcode(read16(script.bytes,e.begin))==Op::parameters &&
        (read16(script.bytes,e.begin+2)==0x10 || read16(script.bytes,e.begin+2)==0x2010);
}
inline Result restore_empty(const std::vector<Source>& inputs) {
    std::vector<Source> sources=inputs;
    std::vector<Bytes> owned(inputs.size());
    std::map<std::string,std::vector<Symbol>> roots;
    std::map<std::string,std::set<Symbol>> original;
    Result result;
    try {
        for(size_t i=0;i<inputs.size();++i) {
            const auto& source=inputs[i];
            if(source.provider.empty() || source.metadata_only)continue;
            const Script script(source.bytes);
            std::set<Symbol> remove;
            for(const auto& [symbol,e]:script.exports)if(extension_point(source.name,symbol) && empty(script,e)) {
                bool available=false;
                for(const auto& other:inputs)if(!other.active && !other.metadata_only && !other.provider.empty() && other.name==source.name) {
                    const Script donor(other.bytes);const auto found=donor.exports.find(symbol);
                    if(found!=donor.exports.end() && !found->second.params && !found->second.flags && !empty(donor,found->second))available=true;
                }
                if(available)remove.insert(symbol);
            }
            if(remove.empty())continue;
            script.unlinked();owned[i].assign(source.bytes.begin(),source.bytes.end());
            auto& bytes=owned[i];bytes.resize(aligned(bytes.size(),4));const auto table=offset(bytes.size());
            for(const auto& [symbol,e]:script.exports)if(!remove.contains(symbol))
                bytes.insert(bytes.end(),source.bytes.begin()+e.record,source.bytes.begin()+e.record+20);
            put32(bytes,32,table);put16(bytes,58,static_cast<uint16_t>(script.exports.size()-remove.size()));
            sources[i].bytes=bytes;
            if(source.active) {
                roots[source.name]={remove.begin(),remove.end()};
                for(const auto& [symbol,_]:script.exports)original[source.name].insert(symbol);
            }
        }
        if(roots.empty())return result;
        result=script_composition::resolve(sources,roots,false);
        for(const auto& [name,symbols]:original) {
            const auto output=std::find_if(result.outputs.begin(),result.outputs.end(),[&](const auto& item){return item.name==name;});
            require(output!=result.outputs.end(),"Lifecycle dependency closure was refused");
            const Script final(output->bytes);
            for(const auto& symbol:symbols)require(final.exports.contains(symbol),"Incomplete lifecycle restoration");
        }
    } catch(const std::exception& error) {
        result.outputs.clear();result.diagnostics.push_back(std::string("Lifecycle transaction refused: ")+error.what());
    }
    return result;
}
}
