#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <utility>

#include "QWControls/Containers/Panel.h"
#include "QWControls/Leaf/Button.h"
#include "QWControls/Leaf/TextBox.h"
#include "QWWindow.h"
#include "QKMemHeap.h"
#include "QCLogger.h"
#include "QG/Image.h"

// Host substitutes for kernel allocation and rendering; input routing is real.
namespace QK::Memory
{
    Heap::Heap() = default;
    Heap::~Heap() = default;
    Heap &Heap::instance() { static Heap heap; return heap; }
    void *Heap::allocate(QC::usize size) { return std::malloc(size); }
    void Heap::free(void *p) { std::free(p); }
}

namespace QC
{
    Logger::Logger() = default;
    Logger &Logger::instance() { static Logger logger; return logger; }
    void Logger::info(const char *, const char *, ...) {}
}

namespace QW
{
    void Window::invalidateRect(const Rect &) { assert(false && "unexpected window rendering"); }
    Rect Window::bounds() const { assert(false && "unexpected window geometry"); return {}; }
    void StyleRenderer::drawButton(const ButtonPaintArgs &) { assert(false && "unexpected button rendering"); }
    void StyleRenderer::drawPanel(const PanelPaintArgs &) { assert(false && "unexpected panel rendering"); }
}

bool QG::ImageSurface::isValid() const { assert(false && "unexpected image rendering"); return false; }

using namespace QW::Controls;
using QK::Event::Modifiers;

class PassiveControl : public ControlBase
{
public:
    void paint(const PaintContext &) override {}
};

static void tab(Panel &root, bool reverse = false)
{
    assert(root.onKeyDown(0x0F, 0x0F, '\t', reverse ? Modifiers::Shift : Modifiers::None));
}

int main()
{
    Panel root;
    Panel nested;
    PassiveControl label;
    TextBox username;
    TextBox password;
    Button hidden;
    Button disabled;
    Button submit;
    Button cancel;
    hidden.setVisible(false);
    disabled.setEnabled(false);
    root.addChild(&label);
    root.addChild(&username);
    root.addChild(&nested);
    nested.addChild(&password);
    nested.addChild(&submit);
    root.addChild(&hidden);
    root.addChild(&disabled);
    root.addChild(&cancel);
    root.setFocused(true);

    tab(root);
    assert(username.isFocused() && root.focusedChild() == &username);
    assert(root.onKeyDown(0x1E, 0x1E, 'a', Modifiers::None));
    assert(std::strcmp(username.text(), "a") == 0);
    tab(root);
    assert(!username.isFocused() && password.isFocused());
    tab(root);
    assert(!password.isFocused() && submit.isFocused());
    tab(root);
    assert(!submit.isFocused() && cancel.isFocused());
    tab(root);
    assert(username.isFocused() && !cancel.isFocused());
    tab(root, true);
    assert(cancel.isFocused());
    tab(root, true);
    assert(submit.isFocused());
    tab(root, true);
    assert(password.isFocused());
    nested.setVisible(false);
    tab(root);
    assert(cancel.isFocused() && !password.isFocused());
    tab(root, true);
    assert(username.isFocused());
    assert(!root.onKeyDown(0x0F, 0x0F, '\t', Modifiers::Ctrl));
    assert(username.isFocused());

    nested.setVisible(true);
    root.setFocusedChild(&cancel);
    int clicks = 0;
    cancel.setClickHandler([](Button *, void *data) { ++*static_cast<int *>(data); }, &clicks);
    for (auto [key, character] : {std::pair{QC::u8{0x1C}, '\n'}, std::pair{QC::u8{0x39}, ' '}})
    {
        assert(root.onKeyDown(key, key, character, Modifiers::None));
        assert(root.onKeyDown(key, key, character, Modifiers::None));
        const int before = clicks;
        assert(!root.onKeyUp(0x1E, 0x1E, Modifiers::None));
        assert(root.onKeyUp(key, key, Modifiers::None));
        assert(clicks == before + 1);
        assert(!root.onKeyUp(key, key, Modifiers::None));
    }
    assert(clicks == 2);
    assert(root.onKeyDown(0x39, 0x39, ' ', Modifiers::None));
    tab(root);
    root.setFocusedChild(&cancel);
    assert(!root.onKeyUp(0x39, 0x39, Modifiers::None));
    assert(clicks == 2);
    assert(!root.onKeyDown(0x39, 0x39, ' ', Modifiers::Ctrl));
    cancel.setEnabled(false);
    assert(!root.onKeyDown(0x1C, 0x1C, '\n', Modifiers::None));
    assert(clicks == 2);
    cancel.setEnabled(true);
    cancel.setBounds({10, 10, 40, 20});
    assert(root.onMouseDown(15, 15, QK::Event::MouseButton::Left));
    assert(root.onMouseUp(15, 15, QK::Event::MouseButton::Left));
    assert(clicks == 3);

    root.setFocusedChild(&nested);
    nested.setFocusedChild(&password);
    root.setFocused(false);
    assert(!password.isFocused());
    root.setFocused(true);
    assert(password.isFocused());
    std::cout << "UI keyboard navigation and activation tests passed\n";
}
