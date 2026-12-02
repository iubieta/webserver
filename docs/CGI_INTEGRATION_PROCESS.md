# Proceso de integración de CGI en Webserv

## Estado actual

### Paso 1 — Compilación (hecho)
- `Makefile`: los 6 `Cgi*.cpp` están en `SRCS` (y por tanto en `LIB_OBJS` para `run_tests`).

### Paso 2 — Identidad y metadatos (hecho)
- `ServerCore` posee `CgiManager cgi_`, `next_conn_id_` y `next_event_tok_`.
- `getPeerInfo` obtiene la IP IPv4 con `getpeername` + `inet_ntop` y rellena
  `ConnectionInfo` **por referencia**; `remoteHost` queda vacío (evita DNS bloqueante).
- `Connection` guarda `id_`, `info_` y `CgiManager* cgi_`, con sus getters.
- Al aceptar un cliente: `new Connection(++next_conn_id_, fd, info, cfg, &cgi_)`.
- Detalles menores: `getId()` devuelve `int` mientras `id_` es `size_t`;
  `getInfo()` devuelve por valor. Conviene `size_t`/`unsigned long` y `const&`.

## Conceptos acordados

- El `connectionId` debe ser estable: el `fd` se recicla y mezclaría dos clientes.
- `epoll` sigue mirando fds; lo que cambia es la etiqueta `epoll_event.data`:
  de `data.fd` a `data.u64` (un token).
- El token es **opaco**: no contiene información, es solo la clave de un mapa.
  `epoll` lo guarda y lo devuelve sin interpretarlo.
- Hay dos mapas con la misma clave: el de `ServerCore` (qué handler y qué fd)
  y el de `CgiManager` (qué proceso y qué pipe, vía `bindEvent`).
- `CgiManager` no llama a epoll: expone `nextPendingInterest`, recibe el token
  con `bindEvent` y ejecuta una operación acotada con `dispatchEvent`.
- Solo IPv4: `getPeerInfo` usa `sockaddr_in`.

## Paso 3 — `epoll` con tokens (diseñado, pendiente)

3.1. En `ServerCore.hpp`: `enum { EP_LISTENER, EP_CLIENT, EP_CGI }` y un
     `struct Endpoint { kind, fd, connId, channel }`. Dos mapas:
     `endpoints_: token -> Endpoint` y `token_of_fd_: fd -> token`.
3.2. `createEvent`/`modifyEvent` (`src/ServerCore.cpp:42-54`): reciben el token,
     escriben `event.data.u64 = token` y pasan el fd explícito a `epoll_ctl`.
     `deleteEvent` sigue igual.
3.3. `initSockets` (`:61-95`) y `handleSocketEvent` (`:222`): registrar listener
     y cliente con `++next_event_tok_` e insertar en los mapas solo si el ADD
     tiene éxito; borrar las entradas en `cleanConnection` (`:96-121`).
3.4. `run()` (`:479-492`): leer `events[i].data.u64`, buscar en `endpoints_`,
     ignorar fichas desconocidas y despachar según `kind`:
     listener -> `handleSocketEvent(fd)`; cliente -> `handleConnectionEvent`;
     CGI -> `cgi_.dispatchEvent(token, flags)`.
     `handleConnectionEvent` debe dejar de leer `event.data.fd` (`:250-251`)
     y pasar el token a sus `modifyEvent` (`:340`).
3.5. Bombeo CGI en cada ciclo: `cgi_.nextPendingInterest()` (API en
     `inc/CgiManager.hpp:46-101`) -> `++next_event_tok_` -> `bindEvent` ->
     `createEvent`; si falla el ADD, `registrationFailed(token)`.
     `dispatchEvent` devuelve `RETIRE`/`TERMINAL`: DEL + `retireEvent(token)`.
     Llamar a `cgi_.tick()` aunque no haya eventos; `nextRetirement()` ->
     DEL -> `retireEvent`; `nextReady()`/`takeResult()` guarda el resultado.
3.6. Al desconectar: `cgi_.detach(connId)` y retirar los bindings. Al parar:
     `beginShutdown()` + `shutdownStep()` hasta `shutdownComplete()` antes de
     que se destruya `CgiManager`.

Verificación: `make re`, `./run_tests`, `sh tests/CGI/run_cgi_all_tests.sh`
y `curl` sobre archivos estáticos (GET y POST).

## Paso 4 — estado `WAITING_CGI` y arranque

4.1. Añadir `WAITING_CGI` a `e_conn_state` (`inc/Connection.hpp:25-32`).
4.2. En `Connection::advance()` (`src/Connection.cpp:~250-290`), cuando
     `decision_.getHandler() == CGI` y el body esté completo (GET termina tras
     cabeceras; POST en `READING_BODY`), llamar
     `cgi_->start(id_, request_, decision_, info_)` (`inc/CgiManager.hpp:35-36`)
     y pasar a `WAITING_CGI`; si `start()` falla, responder 500/502/503.
     `setState()` (`:86`) está declarado pero no definido: implementarlo o no usarlo.
4.3. `processConnections()` (`src/ServerCore.cpp:355-364`): añadir `break`
     para `WAITING_CGI` o entrará en bucle infinito.
4.4. `timeConnections()` (`:382-410`): no cerrar conexiones en `WAITING_CGI`.
4.5. Mapa `connId -> fd` en `ServerCore` (o recorrer `conns_`) para entregar el
     resultado: al llegar `takeResult()`, marcar la conexión como `RESPONDING`
     y cambiar a EPOLLOUT con su token.
4.6. `cleanConnection()` debe llamar `detach(connId)` antes de borrar la
     `Connection`.

Verificación: log de REQUEST seguido de "CGI started", y no un 200 vacío.

## Paso 5 — convertir el resultado CGI en HTTP

5.1. `ResponseBuilder::execute()` (`src/ResponseBuilder.cpp:195-220`) tiene un
     `default: break`: hoy un CGI da 200 vacío. Añadir un método propio
     (`buildCgiResponse`), porque la respuesta se construye **después** del
     resultado asíncrono, no en el `execute()` síncrono.
5.2. Parsear `CgiResult::output` con `CgiResponseParser::parse()`
     (`inc/CgiResponseParser.hpp:39`). Tipos: `DOCUMENT`, `LOCAL_REDIRECT`,
     `CLIENT_REDIRECT`, `REDIRECT_DOCUMENT` (`:9-26`).
5.3. Mapa de estados:
     - SUCCESS + DOCUMENT/REDIRECT_DOCUMENT -> status del script, headers y body.
     - CLIENT_REDIRECT -> 302 + `Location`.
     - LOCAL_REDIRECT -> relanzar `Processor` con el nuevo target y tope de saltos.
     - EXEC_ERROR/IO_ERROR/MEMORY_ERROR/SUPERVISION_ERROR/FAILED/REGISTRATION_ERROR -> 500.
     - CHILD_ERROR -> 502; OUTPUT_LIMIT/GLOBAL_LIMIT -> 503;
       TIMEOUT -> 504; CANCELLED -> cerrar sin respuesta.
5.4. `504` no existe: añadir `GATEWAY_TIMEOUT = 504` a
     `inc/http_status_codes.hpp:13-48` y su mensaje en
     `src/http_status_codes.cpp:7-34`.

Verificación: `curl -i` comprueba status, `Content-Type` y body del script.

## Paso 6 — robustez

6.1. `signalHandler()` (`src/signal.cpp:13-27`): ignorar `SIGPIPE`, que
     `CgiProcess::writeInput` delega al anfitrión (`src/CgiProcess.cpp:242-243`).
6.2. El hijo nunca escribe `errno` en el pipe de exec-error
     (`src/CgiProcess.cpp:211-235`) y el test espera `EXEC_ERROR`
     (`tests/CGI/cgi_manager_event_loop_test.cpp:160-166`): decidir si se
     escribe `errno` en el hijo o si se corrige la expectativa del test.
6.3. Asegurar el orden de apagado del 3.6 (el destructor de `CgiManager`
     llama a `std::terminate()` si quedan procesos).
6.4. `cgiScriptPathAllowed()` (`inc/Processor.hpp:42`) está sin usar:
     decidir si se integra o se elimina.

## Paso 7 — validación end-to-end

7.1. Config real con `cgi .py /usr/bin/python3;` dentro de un `location` con
     `root` (`config/test.conf` hoy no tiene CGI).
7.2. Script en `www/` con shebang, cabecera `Content-Type` y permiso de
     ejecución; otro script que lea el body para POST.
7.3. Pruebas con `curl`: GET con `?query`, POST con body, `PATH_INFO`, script
     inexistente, salida binaria grande y dos CGI simultáneos.

## Decisiones abiertas
- Mapa etiquetado (recomendado) frente a tres mapas separados.
- `LOCAL_REDIRECT`: relanzar pipeline con tope de saltos (recomendado) frente a 302.
- Respuesta CGI: método nuevo en `ResponseBuilder` (recomendado) frente a `case CGI`.
- `504`: ampliar el enum (recomendado) frente a `static_cast`.
- Exec-error: escribir `errno` en el hijo (recomendado) frente a cambiar el test.
