#include "quick_layout.h"
#include "quick_search.h"

#include <cstdio>
#include <cstdlib>

namespace {
int failures = 0;

void Check(bool condition, const char* description) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", description);
    ++failures;
}

void TestLayout() {
    using quick::Action;
    using quick::ButtonLayout;
    const auto defaults = ButtonLayout::Defaults();
    Check(ButtonLayout::Load(L"bad").Save() == defaults.Save(), "Malformed layouts restore defaults");
    Check(ButtonLayout::Load(defaults.Save()).Save() == defaults.Save(), "Default layout round-trips");

    auto layout = ButtonLayout::Load(L"home,timer,shelf,display,wifi,sound,next|timer,search,unknown");
    Check(layout.header.size() == ButtonLayout::MaxHeader, "Header capacity is restored");
    Check(layout.controls.front() == Action::Next, "Overflow remains accessible");
    Check(layout.header.size() + layout.controls.size() == ButtonLayout::Keys.size(),
          "Every valid action appears once");
    Check(!layout.Move(Action::Search, true, 0), "A full header rejects another item");
    Check(layout.Move(Action::Home, false, layout.controls.size()), "An item can move to the end of the grid");
    Check(layout.controls.back() == Action::Home, "The move retains the selected item");
    Check(layout.Move(Action::Search, true, 0) && layout.header.front() == Action::Search,
          "An item can move into an available header slot");
    Check(layout.Move(Action::Search, true, layout.header.size()) && layout.header.back() == Action::Search,
          "Reordering uses gaps between buttons");
    Check(ButtonLayout::Load(layout.Save()).Save() == layout.Save(), "A customized layout round-trips");
}

bool HasResult(const std::wstring& query, quick::SearchKind kind, const std::wstring& target = {}) {
    const auto results = quick::QueryInstant(query);
    return std::any_of(results.begin(), results.end(), [&](const auto& item) {
        return item.kind == kind && (target.empty() || item.target == target);
    });
}

void TestSearch() {
    using quick::SearchKind;
    Check(HasResult(L"docs.example.com:8080/guide?q=notch", SearchKind::Url,
                    L"https://docs.example.com:8080/guide?q=notch"), "Multi-label HTTPS addresses support a port and path");
    Check(HasResult(L"http://localhost:8080/", SearchKind::Url, L"http://localhost:8080/"),
          "Explicit HTTP accepts a local address");
    Check(!HasResult(L"https://", SearchKind::Url), "An address needs a host");
    Check(!HasResult(L"https://example.com/a\"b", SearchKind::Url), "Quotes in a URL must be encoded");
    Check(!HasResult(L"https://example.com/a\tb", SearchKind::Url), "A literal tab is invalid in a URL");
    Check(!HasResult(L"ftp://example.com", SearchKind::Url), "Direct links support HTTP and HTTPS");
    Check(HasResult(L"yt café & music", SearchKind::WebSearch,
                    L"https://www.youtube.com/results?search_query=caf%C3%A9%20%26%20music"), "Site search encodes UTF-8");
    Check(HasResult(L"music yt", SearchKind::WebSearch,
                    L"https://www.youtube.com/results?search_query=music"), "Site search supports suffix shortcuts");
    Check(HasResult(L"2*(3+4)", SearchKind::Math, L"14"), "Arithmetic honors precedence and grouping");
    Check(HasResult(L"10000000000*10000000000", SearchKind::Math, L"1e+20"), "Large results format without integer conversion");
    Check(!HasResult(L"2/0", SearchKind::Math), "Division by zero returns no calculator result");
    Check(!HasResult(std::wstring(600, L'-') + L"1", SearchKind::Math), "Recursive arithmetic has an input limit");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view suite(argv[1]);
    if (suite == "layout") TestLayout();
    else if (suite == "search") TestSearch();
    else return 2;

    std::fflush(stderr);
    // The application and this test share process-lifetime search workers.
    ExitProcess(failures ? EXIT_FAILURE : EXIT_SUCCESS);
}
