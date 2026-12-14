#pragma once
#include "import-options-values.hpp"
#include "semantic-binding-model.hpp"
namespace import_options_schema1530 {
using semantic_binding::Type;
struct Field{const char*key;int id;Type type;};
static const Field fields[]={
 {"copyToPool",1000,Type::Bool},{"conformRate",1006,Type::Bool},{"conformFormatSize",1008,Type::Bool},
 {"askAgain",1004,Type::Bool},{"splitChannels",1001,Type::Bool},{"multipleFiles",1010,Type::Bool},
 {"convertCopyToProject",1005,Type::Bool},{"lineUp",1011,Type::Bool},{"askLineUp",1012,Type::Bool},
 {"splitFileNameFormat",1002,Type::EnumProvider},{"conformRateInfo",1007,Type::String},{"conformFormatSizeInfo",1009,Type::String}};
// Exact current twelve-field variant, independently witnessed by the 69ae page.
// Other variants remain rejected until their key/id/type and native branch are proven.
inline bool capture(const semantic_binding::Page&p,import_options_values::Snapshot&out,const char*&error){
 out={};error=nullptr;
 if(!p.complete){error=p.error?p.error:"import_snapshot_page_incomplete";return false;}
 if(p.offset||p.total!=12||p.count!=12){error="import_snapshot_schema_12_field_variant_required";return false;}
 int values[12]{};
 for(unsigned j=0;j<p.count;++j){const auto&d=p.rows[j];int i=0;for(;i<12;++i)if(!strcmp(d.key,fields[i].key))break;
  if(i==12){error="import_snapshot_unrecognized_key";return false;}
  if(out.present[i]){error="import_snapshot_duplicate_key";return false;}
  if(d.id!=fields[i].id){error="import_snapshot_key_id_mismatch";return false;}
  if(d.type!=fields[i].type){error="import_snapshot_key_type_mismatch";return false;}
  if(!d.binding){error="import_snapshot_binding_missing";return false;}
  if(d.error){error=d.error;return false;}
  if(d.type!=Type::String&&!d.valueKnown){error="import_snapshot_typed_value_unknown";return false;}
  if(d.type==Type::Bool&&(d.integer<0||d.integer>1)){error="import_snapshot_bool_not_zero_one";return false;}
  out.present[i]=true;out.bindings[i]=d.binding;values[i]=d.integer;
 }
 for(int i=0;i<12;++i)if(!out.present[i]){error="import_snapshot_required_key_missing";return false;}
 for(int i=0;i<6;++i)out.ids[i]=fields[i].id;
 out.values={values[0],values[1],values[2]};out.ask=values[3];out.split=values[4];out.multiple=values[5];
 for(int i=0;i<4;++i)out.ancillary[i]=values[6+i];return true;
}
}
