#ifndef NETWORKPROVIDER_HTTPSMOVED_H__
#define NETWORKPROVIDER_HTTPSMOVED_H__

#include <cctype>
#include <string>
#include <string_view>

/*
 * THE ANSWER TO A REQUEST THAT CAME WITHOUT TLS: the same address over https.
 *
 * Two places give it. A server told ToHttps answers every request so
 * (HttpServer, Serve), which is what stands on port 80. And a TLS gate that
 * reads a plain request where a handshake was due (ConnectionManager), so that
 * http typed at the https port is answered too and not dropped.
 *
 * `host` and `target` are the visitor's own words and go back into a header,
 * so only what an address is made of passes.
 */
namespace etcs_http
{

// `port` 0 keeps the port `host` came with; 443 is left unsaid.
inline std::string to_https(std::string_view host, std::string_view target, int port)
{
    std::string_view name = host, kept;
    bool fine = true;
    if (!name.empty() && name.front() == '[')
    {
        const size_t end = name.find(']');
        fine = end != std::string_view::npos && end > 1;
        if (fine)
        {
            if (end + 1 < name.size()) { fine = name[end + 1] == ':'; kept = name.substr(end + 2); }
            for (char c : name.substr(1, end - 1)) fine = fine && (std::isxdigit(static_cast<unsigned char>(c)) || c == ':' || c == '.');
            name = name.substr(0, end + 1);
        }
    }
    else
    {
        if (const size_t at = name.rfind(':'); at != std::string_view::npos) { kept = name.substr(at + 1); name = name.substr(0, at); }
        for (char c : name) fine = fine && (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-');
    }
    fine = fine && !name.empty() && name.size() <= 253 && kept.size() <= 5;
    for (char c : kept) fine = fine && std::isdigit(static_cast<unsigned char>(c));

    if (!fine)
    {
        static constexpr std::string_view line = "This server speaks HTTPS: type https:// before the address.\n";
        return "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(line.size())
             + "\r\nConnection: close\r\n\r\n" + std::string(line);
    }

    bool path = !target.empty() && target.front() == '/' && target.size() <= 2048;
    for (char c : target) path = path && static_cast<unsigned char>(c) > 0x20 && static_cast<unsigned char>(c) < 0x7f;

    std::string to = "https://" + std::string(name);
    if (port == 0)        { if (!kept.empty()) to += ":" + std::string(kept); }
    else if (port != 443) to += ":" + std::to_string(port);
    to += path ? std::string(target) : std::string("/");
    return "HTTP/1.1 301 Moved Permanently\r\nLocation: " + to + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
}

} // namespace etcs_http

#endif // NETWORKPROVIDER_HTTPSMOVED_H__
