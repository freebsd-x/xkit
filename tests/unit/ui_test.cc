// The short way to write a screen (xkit/ui.h): the same widgets as the long way, and a
// Component written with it keeps what the user did.
#include "xkit/application.h"
#include "xkit/component.h"
#include "xkit/ui.h"
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace fbx::xkit::testing {

using namespace fbx::xkit::ui;
using W = std::shared_ptr<Widget>;

TEST(Ui, TheSameWidgetsAsTheLongWay) {
    const std::shared_ptr<FlexColumn> c = Column{Text("Hi"), Button("OK"), Row{Text("a"), Text("b")}}.padding(16).gap(4);
    ASSERT_EQ(c->childCount(), 3u);
    EXPECT_NE(std::dynamic_pointer_cast<TextWidget>(c->children()[0]), nullptr);
    EXPECT_NE(std::dynamic_pointer_cast<ButtonWidget>(c->children()[1]), nullptr);
    const auto row = std::dynamic_pointer_cast<FlexRow>(c->children()[2]);
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->childCount(), 2u);
    EXPECT_EQ(c->padding(), 16);
}

TEST(Ui, AChildThatIsntThereKeepsItsPlace) {
    const auto with = [](bool hint) { return Column{Text("a"), when(hint, Text("hint")), Text("b")}; };
    ASSERT_EQ(with(true)->childCount(), 3u);
    ASSERT_EQ(with(false)->childCount(), 3u);
    EXPECT_EQ(with(false)->children()[1], nullptr);
    EXPECT_NE(with(false)->children()[2], nullptr);
}

TEST(Ui, OneForEach) {
    const std::vector<std::string> names{"Ann", "Bo", "Cy"};
    const auto c = Column{Text("Friends"), each(names, [](const std::string& n) { return Text(n).key(n); })};
    ASSERT_EQ(c->childCount(), 4u);
    EXPECT_EQ(c->children()[2]->key(), "Bo");
    EXPECT_EQ((Column{each(std::vector<int>{}, [](int) { return Text(""); })}->childCount()), 0u);
}

TEST(Ui, MixesWithTheLongWay) {
    const auto old = std::make_shared<Spacer>(1.0f, 8.0f);
    const auto c = Column{old, of(std::make_shared<TextWidget>("x", 14.0f)).key("x")};
    EXPECT_EQ(c->children()[0], old);
    EXPECT_EQ(c->children()[1]->key(), "x");
}

struct Greeter : Component {
    std::string name;
    bool hint = true;
    std::vector<std::string> told;
    template <class F> void change(F f) { setState(f); }
    W build() override {
        return Column{
            when(hint, Text("Type your name")),
            Field(name, [this](const std::string& t) { told.push_back(t); setState([&] { name = t; }); }),
            Text("Hello, " + name),
        };
    }
};

TEST(Ui, AFieldKeepsWhatsTypedWhenAnotherChildGoes) {
    XApplication::requestFocus(nullptr);
    auto g = std::make_shared<Greeter>();
    auto e = g->createElement();
    e->mount(nullptr);
    const auto frame = [&] { e->syncState(); (void)e->getRenderNode()->layout({0, 400, 0, 300}); };
    frame();
    // (what's drawn: a child that isn't there has no box of its own)
    const auto fieldOf = [&]() -> std::shared_ptr<Element> {
        for (const auto& n : e->getRenderNode()->children()[0]->children())
            if (auto o = n->getOwnerElement(); o && std::dynamic_pointer_cast<const TextInputWidget>(o->sourceWidget())) return o;
        return nullptr;
    };
    const auto field = fieldOf();
    ASSERT_NE(field, nullptr);
    XApplication::requestFocus(field);
    shared::InputMessage k{.type_ = shared::InputEventType::KeyPress, .value_a_ = 2, .value_b_ = 1, .modifiers_ = 0, .char_value_ = 0};
    k.char_value_ = 'J';
    (void)field->handleEvent(k);
    ASSERT_EQ(g->told, std::vector<std::string>{"J"});
    g->change([&] { g->hint = false; });                 // the one above it goes
    frame();
    EXPECT_EQ(fieldOf(), field);                         // the same field…
    EXPECT_EQ(XApplication::getFocusedElement(), field); // …with the keyboard still in it
    k.char_value_ = 'o';
    (void)field->handleEvent(k);
    EXPECT_EQ(g->name, "Jo");
    XApplication::requestFocus(nullptr);
}

}  // namespace fbx::xkit::testing
