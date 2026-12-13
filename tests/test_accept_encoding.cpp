/**
 * @file test_accept_encoding.cpp
 * @brief Verify encoding names, deduplication, empty sets, and disabled validation through the HTTP options module.
 */
import std;
import mcr;
import mcpplibs.mtest;

using Methods = mcr::options::AcceptEncodingMethods;
using namespace mcpplibs::mtest;

static_assert(std::is_same_v<std::underlying_type_t<Methods>, std::uint8_t>);
static_assert(std::same_as<decltype(mcr::options::AcceptEncoding::Create({})), mcr::Result<mcr::options::AcceptEncoding>>);
static_assert(std::is_convertible_v<std::initializer_list<std::string>, mcr::options::AcceptEncoding>);
static_assert(noexcept(std::declval<mcr::options::AcceptEncoding const&>().Empty()));
static_assert(std::is_same_v<decltype(std::declval<mcr::options::AcceptEncoding const&>().GetString()), std::string>);

namespace {

    /**
     * @brief Compare an option's serialized names with an expected set, ignoring order.
     * @param option Option whose names are read.
     * @param expected Names the option must state.
     * @return true when both sets hold the same names.
     */
    auto has_names(
        mcr::options::AcceptEncoding const& option,
        std::vector<std::string> expected
    ) -> bool {
        std::string const text{ option.GetString() };
        std::vector<std::string> actual;
        for (auto const part : text | std::views::split(std::string_view{ ", " })) {
            actual.emplace_back(part.begin(), part.end());
        }
        std::ranges::sort(actual);
        std::ranges::sort(expected);
        return actual == expected;
    }

    /**
     * @brief Check defaults, built-in names, custom names, and value semantics.
     */
    auto check_empty_and_names() -> void {
        for (mcr::options::AcceptEncoding const& option : { mcr::options::AcceptEncoding{}, mcr::options::AcceptEncoding::Create({}).value(), mcr::options::AcceptEncoding(std::initializer_list<std::string>{}) }) {
            expect(option.Empty() && option.GetString().empty() && !option.Disabled().value())
                << "default and empty lists must produce a safe, empty option without disabling encodings";
        }

        std::array<std::string_view, 5> const names{ "identity", "deflate", "zlib", "gzip", "disabled" };
        expect(mcr::options::ACCEPT_ENCODING_METHODS_STRING_MAP.size() == names.size())
            << "the exported map must contain all five built-in names";
        for (std::size_t index{ 0 }; index < names.size(); ++index) {
            auto const method{ static_cast<Methods>(index) };
            auto const option = mcr::options::AcceptEncoding::Create({ method, method }).value();
            expect(!option.Empty() && option.GetString() == names[index])
                << "enum values must retain cpr's numeric mapping and deduplicate repeated methods";
            expect(option.Disabled().value() == (method == Methods::disabled))
                << "only the disabled enum must disable encoding handling";
        }
        auto const built_in = mcr::options::AcceptEncoding::Create({ Methods::deflate, Methods::gzip, Methods::zlib, Methods::gzip }).value();
        expect(has_names(built_in, { "deflate", "gzip", "zlib" }) && !built_in.Disabled().value())
            << "enum lists must serialize unique names with comma-space separators in any order";
        mcr::options::AcceptEncoding const custom{ "gzip", "br", "GZIP", "gzip", "x-custom;q=0.5" };
        expect(has_names(custom, { "gzip", "br", "GZIP", "x-custom;q=0.5" }) && !custom.Disabled().value())
            << "custom names must be case-sensitive, deduplicated, and preserved verbatim";
        mcr::options::AcceptEncoding const empty_name{ std::string{} };
        expect(!empty_name.Empty() && empty_name.GetString().empty() && !empty_name.Disabled().value())
            << "one empty name must remain distinct from an empty set";
        mcr::options::AcceptEncoding const with_empty_name{ "", "gzip" };
        expect(has_names(with_empty_name, { "", "gzip" })) << "an empty name must retain its element separator";

        std::string name{ "br" };
        mcr::options::AcceptEncoding owned{ name };
        name = "gzip";
        expect(owned.GetString() == "br") << "custom names must be copied into owned storage";
        mcr::options::AcceptEncoding copied{ owned };
        owned = mcr::options::AcceptEncoding{ "deflate" };
        mcr::options::AcceptEncoding const moved{ std::move(copied) };
        expect(moved.GetString() == "br" && owned.GetString() == "deflate")
            << "copying, moving, and assignment must preserve independent options";
        std::string const binary_name{ "x\0y", 3 };
        expect(mcr::options::AcceptEncoding{ binary_name }.GetString() == binary_name)
            << "custom names must retain embedded null bytes";
    }

    /**
     * @brief Check disabled sentinel validation and creation failures.
     */
    auto check_validation() -> void {
        mcr::options::AcceptEncoding const disabled{ "disabled", "disabled" };
        expect(disabled.Disabled().value() && disabled.GetString() == "disabled")
            << "duplicate disabled strings must be accepted as one sentinel";
        mcr::options::AcceptEncoding const distinct{ "Disabled", " disabled", "disabled " };
        expect(!distinct.Disabled().value()) << "disabled detection must not normalize spelling or whitespace";

        for (mcr::options::AcceptEncoding const& option : {
                 mcr::options::AcceptEncoding::Create({ Methods::disabled, Methods::gzip }).value(),
                 mcr::options::AcceptEncoding{ "disabled", "gzip" },
                 mcr::options::AcceptEncoding{ "disabled", "" } }) {
            std::string const text{ option.GetString() };
            expect(!option.Empty()) << "mixed disabled options must remain constructible and serializable before validation";
            {
                auto const failure = option.Disabled();
                expect(!failure && failure.error().code == mcr::ErrorCode::BAD_FUNCTION_ARGUMENT)
                    << "failure must return the expected error code";
            }
            expect(option.GetString() == text) << "validation failure must leave the stored names unchanged";
        }

        {
            auto const failure = mcr::options::AcceptEncoding::Create({ Methods::gzip, static_cast<Methods>(255) });
            expect(!failure && failure.error().code == mcr::ErrorCode::BAD_FUNCTION_ARGUMENT)
                << "failure must return the expected error code";
        }
    }

} // namespace

UTest accept_encoding{
    "accept_encoding",
    [] {
        "empty and names"_test = [] {
            check_empty_and_names();
        };
        "validation"_test = [] {
            check_validation();
        };
    }
};
