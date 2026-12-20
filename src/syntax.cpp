#include "syntax.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <memory>

namespace lucarne {
namespace {

using Regex = std::unique_ptr<GRegex, decltype(&g_regex_unref)>;

// Matching again from just before a change: lookaheads such as "\b" or "(?=[ \t]*:)" read a little
// past a match, so matches ending this close to the change are matched again too, and the old
// matches are taken back only from this far after it.
constexpr std::size_t contextBytes = 256;

Regex regex(const char* pattern) {
  // Captures map to comment, string/code, keyword/heading, number/value and link/section colors.
  constexpr auto flags = static_cast<GRegexCompileFlags>(G_REGEX_MULTILINE | G_REGEX_OPTIMIZE);
  return Regex(g_regex_new(pattern, flags, GRegexMatchFlags{}, nullptr), g_regex_unref);
}

const GRegex* grammar(Language language) {
  static const auto markdown = regex(
      R"((<!--[\s\S]*?(?:-->|\z))|(^[ \t]*`{3,}[^\r\n]*(?:\r\n|\r|\n)[\s\S]*?(?:^[ \t]*`{3,}[^\r\n]*|\z)|`+[^`\r\n]+`+)|(^[ \t]{0,3}#{1,6}[ \t]+[^\r\n]+)|(\*\*[^*\r\n]+\*\*|__[^_\r\n]+__|^[ \t]*>[^\r\n]*)|(!?\[[^\]\r\n]+\]\([^\)\r\n]+\)))");
  static const auto config = regex(
      R"((^[ \t]*[;#][^\r\n]*|#[^\r\n]*)|("(?:\\.|[^"\\\r\n])*"|'[^'\r\n]*')|(^[ \t]*[\w.-]+(?=[ \t]*[:=]))|(\b(?:true|false|yes|no|null|[+-]?\d+(?:\.\d+)?)\b)|(^[ \t]*\[[^\r\n]+\]))");
  static const auto json = regex(
      R"((//[^\r\n]*)|("(?:\\.|[^"\\\r\n])*"(?![ \t]*:))|("(?:\\.|[^"\\\r\n])*"(?=[ \t]*:))|(\b(?:true|false|null|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)\b))");
  static const auto shell = regex(
      R"((#[^\r\n]*)|("(?:\\.|[^"\\\r\n])*"|'[^'\r\n]*')|(\b(?:if|then|elif|else|fi|for|in|do|done|case|esac|function|while|return|export|set|switch|end)\b)|(\b\d+\b)|(\$\{[^}\r\n]*\}|\$[a-zA-Z_][a-zA-Z_0-9]*))");
  static const auto python = regex(
      R"((#[^\r\n]*)|("""[\s\S]*?(?:"""|\z)|'''[\s\S]*?(?:'''|\z)|"(?:\\.|[^"\\\r\n])*"|'(?:\\.|[^'\\\r\n])*')|(\b(?:def|class|import|from|as|if|elif|else|for|in|while|return|yield|with|async|await|try|except|finally|match|case|lambda|pass|raise|assert|break|continue)\b)|(\b(?:True|False|None|\d+(?:\.\d+)?)\b)|(@[\w.]+))");
  static const auto cpp = regex(
      R"((//[^\r\n]*|/\*[\s\S]*?(?:\*/|\z))|("(?:\\.|[^"\\\r\n])*"|'(?:\\.|[^'\\\r\n])*')|(\b(?:int|char|void|unsigned|float|double|bool|class|struct|enum|namespace|using|template|typename|auto|const|constexpr|static|return|if|else|for|while|switch|case|new|delete|nullptr|public|private|protected|override|virtual)\b)|(\b(?:true|false|0[xX][\da-fA-F]+|\d+(?:\.\d+)?)\b)|(^[ \t]*#[^\r\n]*))");
  switch (language) {
  case Language::Auto:
  case Language::Plain: return nullptr;
  case Language::Markdown: return markdown.get();
  case Language::Configuration: return config.get();
  case Language::Json: return json.get();
  case Language::Shell: return shell.get();
  case Language::Python: return python.get();
  case Language::Cpp: return cpp.get();
  }
  return nullptr;
}

// Control characters other than tab and line breaks cannot appear in markup.
std::size_t countControls(std::string_view text) {
  return static_cast<std::size_t>(std::ranges::count_if(text, [](unsigned char c) {
    return c < 0x20 && c != '\n' && c != '\r' && c != '\t';
  }));
}

// As g_markup_escape_text, appending in place.
void appendEscaped(std::string& markup, std::string_view text) {
  for (std::size_t at = 0; at < text.size();) {
    const auto special = std::min(text.find_first_of("<>&'\"\xC2", at), text.size());
    markup.append(text.substr(at, special - at));
    if (special == text.size()) {
      break;
    }
    at = special + 1;
    switch (text[special]) {
    case '<': markup += "&lt;"; break;
    case '>': markup += "&gt;"; break;
    case '&': markup += "&amp;"; break;
    case '\'': markup += "&#39;"; break;
    case '"': markup += "&quot;"; break;
    default:
      // C1 control characters (U+0080 to U+009F) are restricted in XML.
      if (at < text.size() && static_cast<unsigned char>(text[at]) <= 0x9F) {
        markup += std::format("&#x{:x};", static_cast<unsigned char>(text[at]));
        ++at;
      } else {
        markup += text[special];
      }
    }
  }
}

} // namespace

void SyntaxColors::update(Language language, std::string_view text) {
  const GRegex* pattern = grammar(language);
  const bool fresh = !m_matched || language != m_language;
  if (!fresh && text == m_text) {
    return;
  }
  std::size_t restart = 0;
  std::size_t changeEnd = 0;
  std::ptrdiff_t delta = 0;
  std::vector<Run> runs;
  if (fresh) {
    m_controls = countControls(text);
  } else {
    const std::size_t common = std::min(text.size(), m_text.size());
    const auto prefix = static_cast<std::size_t>(
        std::mismatch(m_text.begin(), m_text.begin() + static_cast<std::ptrdiff_t>(common), text.begin()).first
        - m_text.begin());
    const auto suffix = static_cast<std::size_t>(
        std::mismatch(m_text.rbegin(), m_text.rbegin() + static_cast<std::ptrdiff_t>(common - prefix), text.rbegin())
            .first
        - m_text.rbegin());
    changeEnd = text.size() - suffix;
    delta = static_cast<std::ptrdiff_t>(text.size()) - static_cast<std::ptrdiff_t>(m_text.size());
    m_controls = m_controls - countControls(std::string_view(m_text).substr(prefix, m_text.size() - suffix - prefix))
                 + countControls(text.substr(prefix, changeEnd - prefix));
    // Keep the matches that end well before the change, and match again from the last one's end.
    const std::size_t keepBefore = prefix > contextBytes ? prefix - contextBytes : 0;
    const auto kept = std::ranges::partition_point(m_runs, [keepBefore](const Run& run) { return run.end <= keepBefore; });
    runs.assign(m_runs.begin(), kept);
    restart = runs.empty() ? 0 : runs.back().end;
  }

  GMatchInfo* info = nullptr;
  if (pattern != nullptr && restart < text.size()
      && g_regex_match_full(pattern, text.data(), static_cast<gssize>(text.size()), static_cast<gint>(restart),
                            GRegexMatchFlags{}, &info, nullptr)) {
    do {
      gint start = 0;
      gint end = 0;
      g_match_info_fetch_pos(info, 0, &start, &end);
      Run run{.start = static_cast<std::size_t>(start), .end = static_cast<std::size_t>(end)};
      for (gint group = 1; group <= 5; ++group) {
        gint groupStart = -1;
        if (g_match_info_fetch_pos(info, group, &groupStart, nullptr) && groupStart >= 0) {
          run.color = static_cast<std::uint8_t>(group - 1);
          break;
        }
      }
      runs.push_back(run);
      // Well past the change, a match ending where an old one ended (moved by the edit) means
      // matching goes on exactly as before: take the remaining old matches.
      if (!fresh && run.end >= changeEnd + contextBytes) {
        const auto oldEnd = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(run.end) - delta);
        const auto old = std::ranges::lower_bound(m_runs, oldEnd, {}, &Run::end);
        if (old != m_runs.end() && old->end == oldEnd) {
          for (auto it = old + 1; it != m_runs.end(); ++it) {
            runs.push_back({.start = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(it->start) + delta),
                            .end = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(it->end) + delta),
                            .color = it->color});
          }
          break;
        }
      }
    } while (g_match_info_next(info, nullptr));
  }
  if (info != nullptr) {
    g_match_info_free(info);
  }
  m_language = language;
  m_matched = true;
  m_text.assign(text);
  m_runs = std::move(runs);
}

std::string SyntaxColors::markup(Language language, std::string_view text, std::size_t from, std::size_t to,
                                 const Palette& palette) {
  if (grammar(language) == nullptr) {
    return {};
  }
  update(language, text);
  if (m_controls > 0) {
    return {};
  }
  to = std::min(to, text.size());
  from = std::min(from, to);
  std::string out;
  out.reserve(to - from + 256);
  std::size_t at = from;
  for (auto run = std::ranges::partition_point(m_runs, [from](const Run& run) { return run.end <= from; });
       run != m_runs.end() && run->start < to; ++run) {
    const std::size_t start = std::max(run->start, from);
    const std::size_t end = std::min(run->end, to);
    appendEscaped(out, text.substr(at, start - at));
    out += "<span foreground=\"";
    out += palette[run->color];
    out += "\">";
    appendEscaped(out, text.substr(start, end - start));
    out += "</span>";
    at = end;
  }
  appendEscaped(out, text.substr(at, to - at));
  return out;
}

} // namespace lucarne
