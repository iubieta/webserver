*This project has been created as part of the 42 curriculum by iubieta-, ypacileo, jhvalenc.*

# Webserv

## Description

Webserv is an HTTP/1.1 web server written in C++98 as part of the 42 curriculum. Its goal is to explore how web servers work at the system level, from TCP connections and HTTP message parsing to request routing, response generation and the execution of external programs through CGI (Common Gateway Interface).

The server uses an event-driven architecture based on Linux `epoll` to handle concurrent connections and CGI communication through a single I/O multiplexing instance. Its behaviour is controlled by an NGINX-inspired configuration file.

## Features

- Non-blocking network I/O and token-based event dispatch.
- Multiple listening addresses and ports.
- HTTP request parsing, including Content-Length and chunked request bodies.
- GET, POST and DELETE methods, with configurable method restrictions.
- Static file serving, uploads, directory listings and index files.
- Configurable routes, redirects, error pages and request body limits.
- CGI execution with configurable interpreters, environment variables, arguments and request body forwarding.
- CGI response validation, local and client redirects, execution timeouts and output limits.
- Configurable logging and controlled shutdown.

## Architecture

```text
Client <--> ServerCore (TCP sockets / epoll)
                |
            Connection
                |
          HttpParser / Request
                |
       Processor / Decision <--- ServerConfig / LocationConfig
                |
     +----------+-----------+-----------+
     |          |           |           |
 Static files  Uploads    Redirects    CGI
 Directories   Deletion   Error pages  CgiManager / CgiProcess
     |          |           |           |
     +----------+-----------+     CgiResponseParser
                |                       |
                +-----------+-----------+
                            |
                       HTTP response
                            |
                          Client
```

| Component | Responsibility |
| --- | --- |
| `ConfigParse`, `ServerConfig`, `LocationConfig` | Parse and store server and route configuration. |
| `ServerCore`, `ListeningSocket`, `Connection` | Manage listening sockets, client connections and event tokens. |
| `Buffer`, `HttpParser`, `Request` | Buffer incoming data and parse HTTP request lines, headers and bodies. |
| `Processor`, `Decision` | Resolve routes, validate requests and select handlers. |
| `ResponseBuilder`, `HttpResponse` | Serve files, handle uploads and deletion, generate directory listings, redirects, errors and HTTP responses. |
| `CgiManager`, `CgiProcess` and CGI helpers | Prepare, execute and supervise external programs and interpret their output. |
| `Logger` | Record server activity and diagnostic information. |

A request is received through a TCP socket, parsed, matched against the configuration and dispatched to the appropriate handler. The resulting HTTP response is sent when the client socket is ready for writing. CGI pipe endpoints share the server's `epoll` instance with network sockets.

## Instructions

### Requirements

- Linux with `epoll` support.
- A C++ compiler supporting C++98.
- GNU Make.
- Python 3 and `/bin/sh` for the supplied CGI examples and integration tests.
- Optional testing tools: curl, Valgrind and Siege.

Run the following commands from the repository root.

### Compilation

```sh
make
```

The executable is named `webserv`. The project is compiled with `-std=c++98 -Wall -Wextra -Werror`.

| Command | Description |
| --- | --- |
| `make` | Build the server. |
| `make clean` | Remove object files and dependencies. |
| `make fclean` | Remove build files and executables. |
| `make re` | Clean and rebuild the project. |
| `make test` | Build and run the general test suite. |

To rebuild with verbose logging:

```sh
make fclean
make LOG_LEVEL=DEBUG
```

### CGI build note

If your Makefile does not yet enable `CGI_INTEGRATION_ENABLED`, rebuild with `make fclean` followed by `make CPPFLAGS="-I inc -MMD -MP -DLOG_LEVEL=INFO -DCGI_INTEGRATION_ENABLED"`. This explicit build is intended for the integration snapshot; a final Makefile that enables CGI by default only needs `make`.

### Execution

```sh
./webserv [configuration_file]
```

Without an argument, the server loads `config/default.conf`.

```sh
./webserv config/default.conf
```

Open <http://127.0.0.1:8080/> in a browser, or use:

```sh
curl -i http://127.0.0.1:8080/
```

Press `Ctrl+C` to stop the server.

## Configuration

Configuration files contain `server` blocks and nested `location` blocks. Paths and directives follow the project's own NGINX-inspired syntax, not the complete NGINX configuration language.

```nginx
server {
    listen 8080;
    host 127.0.0.1;
    server_name localhost;
    root www/;
    client_max_body_size 1048576;

    location / {
        allow_methods GET;
        autoindex on;
    }
    location /dino {
        allow_methods GET;
        index index.html;
    }
    location /uploads {
        allow_methods GET POST DELETE;
    }
    location /redirect {
        return 301 /dino/;
    }
}
```

| Directive | Purpose |
| --- | --- |
| `listen`, `host`, `server_name` | Configure listening ports, addresses and server names. |
| `root`, `alias` | Map URI paths to filesystem resources. |
| `allow_methods` | Restrict HTTP methods for a route. |
| `client_max_body_size` | Limit the request body size in bytes. |
| `index`, `autoindex` | Select directory index files or enable directory listings. |
| `error_page` | Configure custom error pages. |
| `return` | Configure redirects. |
| `cgi` | Associate script extensions with interpreters. |

See [`config/default.conf`](config/default.conf), [`config/basic_methods.conf`](config/basic_methods.conf) and [`config/multiserver.conf`](config/multiserver.conf) for existing examples. Check that the configured roots exist before starting a server.

### CGI configuration

The dedicated configuration [`config/cgi_http.conf`](config/cgi_http.conf) uses port 18080 and the root `./www/`, with the following location:

```nginx
location /cgi-bin {
    allow_methods GET POST;
    cgi .py /usr/bin/python3;
    cgi .sh /bin/sh;
}
```

Interpreters must be installed at the configured absolute paths. The demonstration scripts are located in `www/cgi-bin/`: `probe.py`, `cwd.sh` and its companion file `cwd.txt`. Scripts execute with their own directory as the working directory. The diagnostic scripts are intended for local testing only.

## Testing

### Automated tests

```sh
make test
```

For the HTTP-level CGI integration suite, ensure the build has CGI integration enabled, port 18080 is free, and run:

```sh
python3 tests/CGI/run_http_tests.py
```

The runner must launch `config/cgi_http.conf` (update the configuration path in `tests/CGI/run_http_tests.py` if it still points to the former test directory). The runner starts and stops its own server. It covers CGI metadata, binary and chunked POST bodies, relative paths, redirects, malformed responses, timeouts, concurrent requests, descriptor cleanup and shutdown.

### Static content and browser testing

Start the server with the general configuration:

```sh
./webserv config/default.conf
```

Open <http://127.0.0.1:8080/> in a browser. Use the Network tab in developer tools to inspect status codes, response headers, MIME types and resource loading.

From another terminal:

```sh
# HTML and plain text
curl -i http://127.0.0.1:8080/index.html
curl -i http://127.0.0.1:8080/saludo.txt

# CSS, JavaScript and binary image content
curl -i http://127.0.0.1:8080/dino/styles.css
curl -i http://127.0.0.1:8080/dino/script.js
curl -sS -D - -o /tmp/webserv-goku.jpg http://127.0.0.1:8080/images/goku.jpg
cmp www/images/goku.jpg /tmp/webserv-goku.jpg

# Directory listing and missing resource
curl -i http://127.0.0.1:8080/
curl -i http://127.0.0.1:8080/nonexistent-file.txt

# Disallowed method (405)
curl -i -X POST --data-binary 'test' http://127.0.0.1:8080/images/goku.jpg
```

Existing files should return 200 with appropriate content types; missing files should return 404. The binary comparison should succeed without output.

### Upload, retrieve and delete files

Keep the default server running. Use a disposable filename that does not already exist in `www/uploads/`:

```sh
# Create a new file (201)
curl -i -H 'Content-Type: text/plain' --data-binary 'Hello Webserv' \
  http://127.0.0.1:8080/uploads/readme-test.txt

# Retrieve the uploaded content (200)
curl -i http://127.0.0.1:8080/uploads/readme-test.txt

# Delete the test file (204)
curl -i -X DELETE http://127.0.0.1:8080/uploads/readme-test.txt

# Confirm deletion (404)
curl -i http://127.0.0.1:8080/uploads/readme-test.txt
```

This example sends a raw request body rather than a multipart form. Do not use an existing filename: POST may overwrite its content.

### Routing, limits and redirects

Stop the previous server and start:

```sh
./webserv config/basic_methods.conf
```

```sh
# Directory index and redirect
curl -i http://127.0.0.1:8080/index/
curl -i http://127.0.0.1:8080/redir

# Custom error page or built-in fallback
curl -i http://127.0.0.1:8080/nonexistent-file.txt

# Exceed the configured 5,000,000-byte upload limit (413)
head -c 5000001 /dev/zero | curl -i --data-binary @- \
  http://127.0.0.1:8080/uploads/readme-oversized.txt
```

To test multiple listeners, use `config/multiserver.conf` after checking its document roots, or create a configuration with two server blocks using existing roots and distinct ports. Request each port independently and verify that the correct resources are served.

### CGI tests

Stop any previous test server and start:

```sh
./webserv config/cgi_http.conf
```

```sh
# Static file served by the CGI demonstration configuration
curl -i http://127.0.0.1:18080/static.txt

# Basic CGI GET
curl -i http://127.0.0.1:18080/cgi-bin/probe.py

# GET, query string and PATH_INFO
curl -i 'http://127.0.0.1:18080/cgi-bin/probe.py/extra?name=test'

# POST body forwarding
curl -i -H 'Content-Type: text/plain' --data-binary 'Hello CGI' \
  'http://127.0.0.1:18080/cgi-bin/probe.py?mode=echo'

# Relative file access
curl -i http://127.0.0.1:18080/cgi-bin/cwd.sh

# Invalid CGI response (502)
curl -i 'http://127.0.0.1:18080/cgi-bin/probe.py?mode=invalid'

# CGI timeout (504)
curl -i --max-time 45 'http://127.0.0.1:18080/cgi-bin/probe.py?mode=timeout'
```

While the timeout request is running, use another terminal to request `/static.txt` on port 18080. The static response should arrive without waiting for the CGI to finish.

### Memory and load testing

Start the general server under Valgrind, exercise static requests, uploads and deletion, then stop it with `Ctrl+C`:

```sh
valgrind --leak-check=full --show-leak-kinds=all --track-fds=yes \
  ./webserv config/default.conf
```

Repeat with `config/cgi_http.conf` to exercise CGI execution and cleanup.

With a normally running server (not under Valgrind), test concurrent static requests:

```sh
siege -b -c 10 -t 30S http://127.0.0.1:8080/saludo.txt
```

For the evaluation's empty-page test, create a new empty file in the document root (choose an unused filename), run Siege against it and remove it afterwards:

```sh
touch www/readme-empty-test.html
siege -b -c 25 -t 30S http://127.0.0.1:8080/readme-empty-test.html
rm www/readme-empty-test.html
```

With the CGI test server running, also test dynamic requests:

```sh
siege -b -c 10 -t 30S http://127.0.0.1:18080/cgi-bin/probe.py
```

Inspect availability (the evaluation requires above 99.5% for the simple empty-page test), failed transactions, memory usage and open descriptors. Check that the server remains responsive and shuts down cleanly. These examples complement, but do not replace, the official 42 evaluation.

## Repository Structure

```text
webserv/
├── config/   # Configuration examples, including cgi_http.conf
├── docs/     # Technical documentation
├── inc/      # C++ headers
├── res/      # Server resources
├── src/      # C++ implementation
├── tests/    # Test suites and fixtures
├── www/      # Static web content and cgi-bin/ demonstration scripts
├── Makefile
└── README.md
```

## Resources

### Protocols and networking

- [RFC 9110 — HTTP Semantics](https://www.rfc-editor.org/rfc/rfc9110)
- [RFC 9112 — HTTP/1.1](https://www.rfc-editor.org/rfc/rfc9112)
- [RFC 7230 — Message Syntax and Routing](https://www.rfc-editor.org/rfc/rfc7230) and [RFC 7231 — Semantics and Content](https://www.rfc-editor.org/rfc/rfc7231) — historical references used during development.
- [RFC 1945 — HTTP/1.0](https://www.rfc-editor.org/rfc/rfc1945)
- [RFC 3875 — CGI/1.1](https://www.rfc-editor.org/rfc/rfc3875) — CGI meta-variables, invocation and response formats.
- [MDN — HTTP](https://developer.mozilla.org/en-US/docs/Web/HTTP)
- [IANA — HTTP Status Codes](https://www.iana.org/assignments/http-status-codes/http-status-codes.xhtml) and [Media Types](https://www.iana.org/assignments/media-types/media-types.xhtml)
- [Beej's Guide to Network Programming](https://beej.us/guide/bgnet/)
- [NGINX documentation](https://nginx.org/en/docs/) — configuration design reference.

### System programming and tools

- Linux manual pages: [epoll(7)](https://man7.org/linux/man-pages/man7/epoll.7.html), [socket(2)](https://man7.org/linux/man-pages/man2/socket.2.html), [fcntl(2)](https://man7.org/linux/man-pages/man2/fcntl.2.html), [fork(2)](https://man7.org/linux/man-pages/man2/fork.2.html), [pipe(2)](https://man7.org/linux/man-pages/man2/pipe.2.html), [dup(2)](https://man7.org/linux/man-pages/man2/dup.2.html), [execve(2)](https://man7.org/linux/man-pages/man2/execve.2.html), [waitpid(2)](https://man7.org/linux/man-pages/man2/wait.2.html), [signal(7)](https://man7.org/linux/man-pages/man7/signal.7.html).
- [cppreference](https://en.cppreference.com/w/cpp) and [GNU Make manual](https://www.gnu.org/software/make/manual/make.html).
- [curl manual](https://curl.se/docs/manpage.html), [Valgrind manual](https://valgrind.org/docs/manual/manual.html), [Siege](https://www.joedog.org/siege-home/) and [Python http.client](https://docs.python.org/3/library/http.client.html).

### Project documentation

- [42 project subject](docs/en.subject.pdf)
- [HTTP reference](docs/HTTP-REFERENCE.md)
- [Configuration file design](docs/CONFIGURATION-FILE.md)
- [Server core](docs/SERVER-CORE.md)
- [CGI architecture](docs/CGI-ACHITECTURE.md)
- [CGI integration](docs/CGI_INTEGRATION_PROCESS.md)
- [Testing](docs/TESTING.md)

### Use of AI

For the CGI module and its integration, AI was used as a learning and technical assistance tool. Its use included:

- Studying RFC 3875 and Linux system calls.
- Discussing architecture, process management, pipes and event-loop integration.
- Implementation guidance, including code suggestions, code review and debugging.
- Preparing test scripts and fixtures, analysing test results and investigating resource management.

## Authors

- `iubieta-`
- `ypacileo`
- `jhvalenc`
