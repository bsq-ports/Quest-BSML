#include "BSML/TypeHandlers/TabHandler.hpp"
#include "logging.hpp"
#include "SSL10n.hpp"

namespace BSML {
    static TabHandler tabHandler{};

    TabHandler::Base::PropMap TabHandler::get_props() const {
        return {
            { "tabName", {"tab-name"}},
            { "tabNameKey", {"tab-name-key"}}
        };
    }

    TabHandler::Base::SetterMap TabHandler::get_setters() const {
        return {
            { "tabName",    [](auto component, auto value){ component->set_tabName(value); if (value.empty()) ERROR("Tabname can not be empty!"); }},
            { "tabNameKey", [](auto component, auto value){
                auto text = SSL10n::GetOptional(value);
                if(text.has_value()){
                    component->set_tabName(text.value());
                }else{
                    component->set_tabKey(value);
                }
            }}
        };
    }
}
