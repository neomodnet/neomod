// Copyright (c) 2026, WH, All rights reserved.
#include "CBaseUIStyledTextbox.h"

#include "KeyBindings.h"
#include "KeyboardEvent.h"
#include "UniString.h"

#include <string>
#include <string_view>
#include <utility>

CBaseUIStyledTextbox::CBaseUIStyledTextbox(std::string name) : CBaseUIStyledTextEntry(std::move(name)) {}

CBaseUIStyledTextbox::~CBaseUIStyledTextbox() = default;

CBaseUIStyledTextbox *CBaseUIStyledTextbox::setChangeCallback(std::function<void(std::string_view)> callback) {
    this->changeCallback = std::move(callback);
    return this;
}

CBaseUIStyledTextbox *CBaseUIStyledTextbox::setFilter(std::function<bool(char32_t)> filter) {
    this->filter = std::move(filter);
    return this;
}

void CBaseUIStyledTextbox::visit() {
    this->requestFocus();
    this->selectAll();
    this->tickCaret();
}

void CBaseUIStyledTextbox::commit() {
    if(!this->visitText) return;
    const bool changed = this->text != *this->visitText;
    this->visitText.reset();
    if(changed && this->changeCallback) this->changeCallback(this->text);
}

void CBaseUIStyledTextbox::revert() {
    if(!this->visitText) return;
    this->setText(*this->visitText);
    this->visitText.reset();
}

void CBaseUIStyledTextbox::onKeyDown(KeyboardEvent &e) {
    const SCANCODE key = e.getScanCode();
    // Tab and the function keys go on to whatever handles keys after the field
    if(!this->isFocused() || !this->isVisible() || key == KEY_TAB || (key >= KEY_F1 && key <= KEY_F12)) return;
    if(key == KEY_ESCAPE || (key == KEY_Z && (e.getModifiers() & KEYMOD_CONTROL) && !(e.getModifiers() & KEYMOD_ALT))) {
        e.consume();
        this->revert();
        this->stealFocus();
        return;
    }
    if(key == KEY_ENTER || key == KEY_NUMPAD_ENTER) {
        e.consume();
        this->stealFocus();
        return;
    }

    if(!this->visitText) this->visitText = this->text;
    const std::string before = this->text;
    CBaseUITextbox::onKeyDown(e);
    this->edited(before);
}

void CBaseUIStyledTextbox::onTextInput(std::string_view text) {
    std::string taken;
    for(const char32_t character : UniString::codepoints(text)) {
        if(this->takes(character)) taken += UniString::to_utf8(std::u32string_view{&character, 1});
    }
    if(taken.empty()) return;

    if(!this->visitText) this->visitText = this->text;
    const std::string before = this->text;
    CBaseUITextbox::onTextInput(taken);
    this->edited(before);
}

void CBaseUIStyledTextbox::onTextComposition(const TextComposition &composition) {
    // composing over the selection edits the text too
    if(!composition.text.empty() && !this->visitText) this->visitText = this->text;
    CBaseUITextbox::onTextComposition(composition);
}

void CBaseUIStyledTextbox::onFocusStolen() {
    CBaseUITextbox::onFocusStolen();
    this->commit();
}

bool CBaseUIStyledTextbox::takes(char32_t character) const {
    return character >= 32 && character != 127 && (!this->filter || this->filter(character));
}

void CBaseUIStyledTextbox::edited(const std::string &before) {
    if(this->text == before) return;

    // (a paste brings whatever the clipboard has)
    std::u32string kept;
    for(const char32_t character : UniString::to_utf32(this->text)) {
        if(this->takes(character)) kept.push_back(character);
    }
    if(std::string filtered = UniString::to_utf8(kept); filtered != this->text) this->setText(std::move(filtered));
}
