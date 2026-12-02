// ServerCore.hpp
// ----------------------------------------------------------------------------

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <netinet/in.h>
#include <new>
#include <stdexcept>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <sstream>
#include <arpa/inet.h>

#include "../inc/ServerCore.hpp"
#include "../inc/log_macros.hpp"
#include "../inc/signal.hpp"

// Constructors ---------------------------------------------------------------
ServerCore::ServerCore(std::vector<ServerConfig> configs) : 
	configs_(configs),
	next_conn_id_(0),
	next_event_tok_(0)
{
	epoll_fd_ = epoll_create(1);
	if (epoll_fd_ < 0) {
		throw std::runtime_error("epoll creation failed");
	}
    // Prevent CGI programs from inheriting the epoll descriptor.
    if (fcntl(epoll_fd_, F_SETFD, FD_CLOEXEC) < 0)
    {
        close(epoll_fd_);
        epoll_fd_ = -1;
        throw std::runtime_error("epoll FD_CLOEXEC failed");
    }
}

ServerCore::~ServerCore() {
	//closeConnections();
	//closeSockets();
	//close(epoll_fd_);
    if (!shutdownServer())
        LOG_CRITICAL("ServerCore: failed to complete shutdown");

    if (epoll_fd_ >= 0)
    {
        close(epoll_fd_);
        epoll_fd_ = -1;
    }
}

// Private Methods ------------------------------------------------------------

// Event handlers
int ServerCore::createEvent(int fd, EventToken tok, uint32_t mask) {
	LOG_DEBUG("ServerCore: creating epoll_event ->"
		<< " MASK: " << mask
		<< " fd: " << fd
		<< " token: " << tok
	);
	struct epoll_event	event = {};
	event.events = mask;
	// event.data.fd = fd;
	event.data.u64 = tok;
	return epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &event);
}

int ServerCore::modifyEvent(int fd, EventToken tok, uint32_t mask) {
	LOG_DEBUG("ServerCore: modifying epoll_event ->"
		<< " MASK: " << mask
		<< " fd: " << fd
		<< " token: " << tok
	);
	struct epoll_event	event = {};
	event.events = mask;
	// event.data.fd = fd;
	event.data.u64 = tok;
	return epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &event);
}

int ServerCore::deleteEvent(int fd) {
	return epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, NULL);
}

void ServerCore::registerListener(EventToken tok, ListeningSocket *ls, ServerConfig* cfg) {
    // Se inicializa los atributos de endpoint, para que evitar comportamientos indefinidos.
	Endpoint ep = {};
	ep.type_ = EP_LISTENER;
	ep.fd_ = ls->getFd();
	//ep.conn_id_ = not relevant;
	//ep.channel_ = not relevant;
	
	Listener listener(ls, cfg);
	endpoints_.insert(std::pair<EventToken, Endpoint>(tok, ep));
	socks_.insert(std::pair<EventToken, Listener>(tok, listener));
}

// Socket init based on server config
void ServerCore::initSockets() {
	LOG_DEBUG("ServerCore: initializing server sockets");

	std::vector<ServerConfig>::iterator it;
	std::vector<ServerConfig>::iterator ite = configs_.end();
	// For each config init a socket
	for (it = configs_.begin(); it != ite; ++it) {

		// Create new socket
		ListeningSocket *ls = new ListeningSocket(it->getHost(), it->getListen());
		if (!ls->setup()) {
			LOG_WARNING("ServerCore: socket init failed");
			delete ls;
			continue;
		}
		
		// Add the socket to epoll monitoring
		// struct epoll_event	event;
		// memset(&event, 0, sizeof(event));
		// event.events = EPOLLIN;
		// event.data.fd = ls->getFd();
		// if (epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, event.data.fd, &event) < 0) {

        // Prevent event token reuse after counter overflow.
        if (next_event_tok_ == std::numeric_limits<EventToken>::max())
        {
            LOG_CRITICAL("ServerCore: event token space exhausted");
            delete ls;
            break;
        }
		
		// If epoll adding fails delete the socket
		EventToken token = ++next_event_tok_;
		if (createEvent(ls->getFd(), token, EPOLLIN) < 0) {
			int err = errno;
			LOG_WARNING("ServerCore: epoll_ctl failed, " 
				<< "fd: " << ls->getFd()
				<< ", error: " << strerror(err)
			);
			delete ls;
			continue;
		}
		
		// Add the socket to listening socket map
		registerListener(token, ls, &(*it));
		LOG_DEBUG("ServerCore: socket initiated ->"
			<< " token: " << token
			<< " fd: " << ls->getFd());
	}
}

// Connection cleaning 
void ServerCore::cleanConnection(EventToken token)
{
	std::map<EventToken, Connection*>::iterator	it;
	int										saved_error;

	LOG_DEBUG("ServerCore: cleaning connection -> token: " << token);
	it = conns_.find(token);
	if (it == conns_.end())
	{
		LOG_WARNING("ServerCore: token not found in connection map");
		return;
	}
	Connection *conn = it->second;
    // Detach any CGI execution owned by this connection.
    if (cgi_.contains(conn->getId()))
    {
        if (!cgi_.detach(conn->getId()))
        {
            LOG_WARNING("ServerCore: CGI detach failed ->"
                << " connection id: " << conn->getId());
        }
    }

	if (deleteEvent(conn->getFd()) < 0)
	{
		saved_error = errno;
		LOG_WARNING("ServerCore: epoll deletion failed, " << strerror(saved_error));
	}

	conn->disconnect();
	delete conn;
	conns_.erase(token);
	endpoints_.erase(token);
	LOG_INFO("connection closed");
}

void ServerCore::closeSockets() {
	LOG_DEBUG("ServerCore: closing sockets");
	while (!socks_.empty()) {
		EventToken token = socks_.begin()->first;
		Listener ls = socks_.begin()->second;
		delete ls.sock_;
		socks_.erase(token);
		endpoints_.erase(token);
	}
}

void ServerCore::closeConnections() {
	LOG_DEBUG("ServerCore: closing connections");
	while (!conns_.empty()) {
		// Cleans alway first element, no pointer update needed
		cleanConnection(conns_.begin()->first);
	}
}

bool getPeerInfo(int conn_fd, CgiEnvironmentBuilder::ConnectionInfo &info) {
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	if (getpeername(conn_fd, reinterpret_cast<struct sockaddr*>(&addr), &len) == -1) {
		LOG_WARNING("ServerCore: getpeername failed, " << strerror(errno));
		return false;
	}

	char ip[INET_ADDRSTRLEN];
	if (inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip)) == NULL) {
		LOG_WARNING("ServerCore: inet_ntop failed, " << strerror(errno));
		return false;
	}
	info.remoteAddress = ip;
	return true;
}

void ServerCore::registerConnection(EventToken token, Connection* conn) {
	Endpoint ep = {};
	ep.type_ = EP_CLIENT;
	ep.fd_ = conn->getFd();
	ep.conn_id_ = conn->getId();
	//ep.channel_ = not relevant;
	
	endpoints_.insert(std::pair<EventToken, Endpoint>(token, ep));
	conns_.insert(std::pair<EventToken, Connection*>(token, conn));
}

// Register pending CGI interests in the server event loop.
// Return false on unrecoverable registration errors.
bool ServerCore::registerCgiInterests()
{
    CgiManager::EventInterest   interest;
    bool                        inserted;

    while (cgi_.nextPendingInterest(interest))
    {
        // Prevent the event token counter from wrapping around.
        if (next_event_tok_ == std::numeric_limits<EventToken>::max())
        {
            LOG_WARNING("ServerCore: event token counter exhausted");
            if (!cgi_.failRegistration(interest.connectionId))
                LOG_WARNING("ServerCore: failed to mark CGI registration error");
            return false;
        }
        EventToken token = ++next_event_tok_;

        CgiManager::BindResult result = cgi_.bindEvent(token, interest.connectionId, interest.channel);

        if (result != CgiManager::CGI_BIND_OK)
        {
            LOG_WARNING("ServerCore: CGI event binding failed ->"
                << " token: " << token
                << " result: " << result);
            if (!cgi_.failRegistration(interest.connectionId))
            {
                LOG_WARNING("ServerCore: failed to mark CGI registration error");
                return false;
            }
            // Continue after a recoverable binding failure.
            if (result == CgiManager::CGI_BIND_MEMORY_ERROR)
                continue;
            return false;
        }

        // Build the CGI endpoint using the pending interest.
        Endpoint ep = {};

        ep.type_ = EP_CGI;
        ep.fd_ = interest.fd;
        ep.conn_id_ = interest.connectionId;
        ep.channel_ = interest.channel;

        // Insert the endpoint without overwriting an existing token.
        try
        {
            inserted = endpoints_.insert(std::make_pair(token, ep)).second;
        }
        catch (const std::bad_alloc&)
        {
            if (!cgi_.registrationFailed(token))
                return false;

            continue;
        }
        if (!inserted)
        {
            if (!cgi_.registrationFailed(token))
                LOG_WARNING("ServerCore: CGI binding rollback failed");

            LOG_WARNING("ServerCore: CGI endpoint insertion failed ->"
                << " token: " << token);

            return false;
        }

        // Register the CGI descriptor in the server epoll instance.
        if (createEvent(interest.fd, token, interest.flags) < 0)
        {
            const int error = errno;

            LOG_WARNING("ServerCore: CGI epoll registration failed ->"
                << " token: " << token
                << " fd: " << interest.fd
                << " errno: " << error
                << " reason: " << strerror(error));
            // Preserve the binding if the descriptor is already registered.
            if (error == EEXIST)
            {
                if (!cgi_.failRegistration(interest.connectionId))
                    LOG_WARNING("ServerCore: failed to mark CGI registration error");
                return false;
            }
            // Roll back the binding when no epoll registration was created.
            if (!cgi_.registrationFailed(token))
            {
                LOG_WARNING("ServerCore: CGI binding rollback failed");
                return false;
            }
            endpoints_.erase(token);

            // Continue after a recoverable epoll resource failure.
            if (error == ENOMEM || error == ENOSPC)
                continue;

            return false;
        }

        LOG_DEBUG("ServerCore: CGI interest registered ->"
            << " token: " << token
            << " connection id: " << interest.connectionId
            << " channel: " << interest.channel
            << " fd: " << interest.fd
            << " mask: " << interest.flags
        );
    }
    return true;
}

// Retire a completed CGI endpoint from the server event loop.
bool ServerCore::retireCgiEndpoint(EventToken token, const CgiManager::EventBinding& binding)
{
    std::map<EventToken, Endpoint>::iterator it;

    it = endpoints_.find(token);
    // Verify that the endpoint exists in the server registry.
    if (it == endpoints_.end())
    {
        LOG_WARNING("ServerCore: CGI endpoint not found ->"
            << " token: " << token
            << " connection id: " << binding.connectionId
            << " fd: " << binding.fd);
        return false;
    }

    const Endpoint& endpoint = it->second;
    // Verify consistency between the endpoint and the CGI binding.
    if (endpoint.type_ != EP_CGI ||
        endpoint.fd_ != binding.fd ||
        endpoint.conn_id_ != binding.connectionId ||
        endpoint.channel_ != binding.channel)
    {
        LOG_WARNING("ServerCore: CGI endpoint mismatch ->"
            << " token: " << token
            << " connection id: " << binding.connectionId
            << " fd: " << binding.fd
            << " channel: " << binding.channel);
        return false;
    }

    // Remove the descriptor from epoll before closing it.
    if (deleteEvent(binding.fd) < 0)
    {
        const int error = errno;
        if (error != ENOENT)
        {
            LOG_WARNING("ServerCore: CGI epoll retirement failed ->"
                << " token: " << token
                << " fd: " << binding.fd
                << " errno: " << error
                << " reason: " << strerror(error));
            return false;
        }
        // The descriptor is already absent from this epoll instance.
        LOG_DEBUG("ServerCore: CGI descriptor already removed ->"
            << " token: " << token
            << " fd: " << binding.fd);
    }

    // Retire the CGI binding and close its descriptor.
    if (!cgi_.retireEvent(token))
    {
        LOG_WARNING("ServerCore: CGI binding retirement failed ->"
            << " token: " << token
            << " connection id: " << binding.connectionId
            << " fd: " << binding.fd
            << " channel: " << binding.channel);
        return false;
    }

    // Remove the retired endpoint from the server registry.
    endpoints_.erase(it);

    LOG_DEBUG("ServerCore: CGI endpoint retired ->"
        << " token: " << token
        << " connection id: " << binding.connectionId
        << " fd: " << binding.fd
        << " channel: " << binding.channel);

    return true;
}

// Retire all pending CGI endpoints from the server event loop.
bool ServerCore::retireCgiEvents()
{
    EventToken token;
    CgiManager::EventBinding binding;

    // Process all pending CGI retirements.
    while (cgi_.nextRetirement(token, binding))
    {
        if (!retireCgiEndpoint(token, binding))
            return false;
    }

    return true;
}

// Supervise CGI processes and maintain their epoll registrations.
bool ServerCore::maintainCgi()
{
    CgiManager::SupervisionResult result;

    // Supervise children, timeouts and completed channels.
    result = cgi_.tick();

    // Retire completed channels even after a supervision error.
    if (!retireCgiEvents())
        return false;

    if (result == CgiManager::CGI_SUPERVISION_ERROR)
    {
        LOG_WARNING("ServerCore: CGI supervision failed");
        return false;
    }

    // Update processes after retiring their completed channels.
    result = cgi_.tick();

    if (result == CgiManager::CGI_SUPERVISION_ERROR)
    {
        LOG_WARNING("ServerCore: CGI supervision failed after retirement");
        return false;
    }

    // Register newly available CGI channels.
    if (!registerCgiInterests())
        return false;

    // Deliver completed CGI results to their connections.
    if (!collectCgiResults())
        return false;

    return true;
}

// Drain all CGI processes during controlled server shutdown.
bool ServerCore::drainCgi()
{
    struct epoll_event events[EVENTS_MAX];
    CgiManager::SupervisionResult result;
    int eventCount;

    while (!cgi_.shutdownComplete())
    {
        // Supervise terminating CGI processes.
        result = cgi_.shutdownStep();

        // Remove completed CGI channels before closing their descriptors.
        if (!retireCgiEvents())
            return false;

        if (result == CgiManager::CGI_SUPERVISION_ERROR)
        {
            LOG_WARNING("ServerCore: CGI shutdown supervision failed");
            return false;
        }

        // Update cleanup after retiring CGI channels.
        result = cgi_.shutdownStep();

        if (result == CgiManager::CGI_SUPERVISION_ERROR)
        {
            LOG_WARNING("ServerCore: CGI shutdown cleanup failed");
            return false;
        }

        if (cgi_.shutdownComplete())
            break;

        // Wait before checking child termination again.
        eventCount = epoll_wait(epoll_fd_, events, EVENTS_MAX, TIMEOUT_EPOLL);

        if (eventCount < 0)
        {
            const int error = errno;

            if (error == EINTR)
                continue;

            LOG_WARNING("ServerCore: CGI shutdown epoll_wait failed ->"
                << " errno: " << error
                << " reason: " << strerror(error));

            return false;
        }
    }

    LOG_DEBUG("ServerCore: CGI shutdown completed");

    return true;
}

// Stop accepting clients and release active CGI executions.
bool ServerCore::shutdownServer()
{
    // Skip shutdown if all managed resources are already released.
    if (conns_.empty() && socks_.empty() && endpoints_.empty() && cgi_.shutdownComplete())
        return true;

    LOG_DEBUG("ServerCore: starting controlled shutdown");

    cgi_.beginShutdown();

    closeConnections();
    closeSockets();

    if (!drainCgi())
    {
        LOG_CRITICAL("ServerCore: CGI shutdown incomplete");
        return false;
    }

    LOG_DEBUG("ServerCore: controlled shutdown completed");

    return true;
}

// Collect completed CGI results from the CGI manager.
bool ServerCore::collectCgiResults()
{
    unsigned long connectionId;

    while (cgi_.nextReady(connectionId))
    {
        CgiManager::CgiResult result;

        // Consume the completed CGI result.
        if (!cgi_.takeResult(connectionId, result))
        {
            LOG_WARNING("ServerCore: failed to collect CGI result ->"
                << " connection id: " << connectionId);
            return false;
        }

        LOG_DEBUG("ServerCore: CGI result collected ->"
            << " connection id: " << result.connectionId
            << " status: " << result.status
            << " output bytes: " << result.output.size());

        // Find the connection that requested the CGI execution.
        Connection* conn = findConnectionById(result.connectionId);
        if (conn == NULL)
        {
            LOG_DEBUG("ServerCore: discarding CGI result ->"
                << " connection no longer exists"
                << " id: " << result.connectionId);
            continue;
        }
        // Deliver the result to its owning connection.
        if (!conn->acceptCgiResult(result))
        {
            LOG_WARNING("ServerCore: CGI result rejected ->"
                << " connection id: " << result.connectionId);
            return false;
        }
    }

    return true;
}

// Find a client connection by its logical identifier.
Connection* ServerCore::findConnectionById(unsigned long connectionId) const
{
    std::map<EventToken, Connection*>::const_iterator it;

    for (it = conns_.begin(); it != conns_.end(); ++it)
    {
        if (it->second->getId() == connectionId)
            return it->second;
    }

    return NULL;
}

int ServerCore::handleSocketEvent(epoll_event &event)
{
	//int	fd = event.data.fd;
	EventToken token = event.data.u64;
	
	std::map<EventToken, Listener>::iterator		it;
	const ListeningSocket					*ls;
	
	int										conn_fd;
	CgiEnvironmentBuilder::ConnectionInfo	conn_info;
	int										flags;
	int										saved_error;

	/*LOG_DEBUG("ServerCore: handling socket event -> "
		<< "token: " << event.data.u64
		<< "port: " << socks_.at(fd).cfg_->getListen());
	it = socks_.find(token);
	if (it == socks_.end())
	{
		LOG_WARNING("ServerCore: fd not found in socket map");
		return -1;
	}*/

    it = socks_.find(token);
    if (it == socks_.end()) {
		LOG_WARNING("ServerCore: fd not found in socket map");
		return -1;
    }

	LOG_DEBUG("ServerCore: handling socket event -> "
		<< "token: " << token
		<< " port: " << it->second.cfg_->getListen());

	ls = it->second.sock_;
	conn_fd = ls->acceptClient();
	if (conn_fd < 0)
	{
		saved_error = errno;
		LOG_WARNING("ServerCore: accept failed, " << strerror(saved_error));

		// No siempre hay un cliente disponible cuando llegamos a accept().
		if (saved_error == EAGAIN || saved_error == EWOULDBLOCK
			|| saved_error == EINTR)
			return 0;

		return -1;
	}
	LOG_DEBUG("ServerCore: client accepted -> connection fd: " << conn_fd);
    // Prevent CGI programs from inheriting client sockets.
    if (fcntl(conn_fd, F_SETFD, FD_CLOEXEC) < 0)
    {
        LOG_WARNING("ServerCore: client FD_CLOEXEC failed");
        close(conn_fd);
        return -1;
    }

	// Reads actual fd flags
	flags = fcntl(conn_fd, F_GETFL, 0);
	if (flags < 0)
	{
		saved_error = errno;
		LOG_WARNING("ServerCore: fcntl failed, " << strerror(saved_error));
		close(conn_fd);
		return -1;
	}

	if (fcntl(conn_fd, F_SETFL, flags | O_NONBLOCK) < 0)
	{
		saved_error = errno;
		LOG_WARNING("ServerCore: fcntl failed, " << strerror(saved_error));
		close(conn_fd);
		return -1;
	}
	LOG_DEBUG("ServerCore: connection fd set as non-blocking");

	if (getPeerInfo(conn_fd, conn_info) == false) {
		LOG_WARNING("ServerCore: getting peer info failed");
		close(conn_fd);
		return -1;
	}
    // Prevent reuse of event tokens and connection identifiers.
    if (next_event_tok_ == std::numeric_limits<EventToken>::max() ||
        next_conn_id_ == std::numeric_limits<size_t>::max())
    {
        LOG_CRITICAL("ServerCore: identifier space exhausted");
        close(conn_fd);
        return -1;
    }
	EventToken conn_token = ++next_event_tok_;
	if (createEvent(conn_fd, conn_token, EPOLLIN) < 0)
	{
		saved_error = errno;
		LOG_WARNING("ServerCore: epoll ADD failed, " << strerror(saved_error));
		close(conn_fd);
		return -1;
	}

	Connection* conn = new Connection(++next_conn_id_, conn_fd, conn_info, it->second.cfg_, &cgi_);
	registerConnection(conn_token, conn);
	LOG_INFO("port " << ls->getPort() 
		<< ": new connection stablished"
	);
	return conn_fd;
}

// Connections events handler
int ServerCore::handleConnectionEvent(epoll_event &event)
{
	EventToken token = event.data.u64;

	std::map<EventToken, Connection*>::iterator	it;
	Connection							*conn;
	ssize_t								io_bytes;
	int									saved_error;

	LOG_DEBUG("ServerCore: handling connection event -> "
		<< "token: " << token);

	it = conns_.find(token);
	if (it == conns_.end())
	{
		LOG_WARNING("ServerCore: token not found in connection map");
		return -1;
	}
	conn = it->second;

	if (event.events & EPOLLERR)
	{
		LOG_DEBUG("ServerCore: event type -> EPOLLERR");
		cleanConnection(token);
		return -1;
	}

	if (event.events & EPOLLIN)
	{
		LOG_DEBUG("ServerCore: event type -> EPOLLIN");
		io_bytes = conn->readFromFd();
		// LOG_DEBUG("ServerCore: read bytes -> " << io_bytes);

		if (io_bytes < 0)
		{
			//LOG_WARNING("ServerCore: recv failed, ");
			cleanConnection(token);
			return -1;
		}

		if (io_bytes == 0)
		{
			//LOG_DEBUG("ServerCore: client disconnected");

			// Si ya hay una respuesta pendiente, conservamos el socket
			// para enviarla. El fin de lectura no prohíbe escribir.
			if (conn->wantsWrite())
			{
				if (modifyEvent(conn->getFd(), token, EPOLLOUT) < 0)
				{
					saved_error = errno;
					LOG_WARNING("ServerCore: epoll MOD failed, " << strerror(saved_error));
					cleanConnection(token);
					return -1;
				}
				return 0;
			}

			// Política actual: sin respuesta pendiente, cerramos.
			// No completamos una petición truncada usando EOF.
			cleanConnection(token);
			return 0;
		}

		return static_cast<int>(io_bytes);
	}

	if (event.events & EPOLLHUP)
	{
		LOG_DEBUG("ServerCore: event type -> EPOLLHUP");
		cleanConnection(token);
		return 0;
	}

	if (event.events & EPOLLOUT)
	{
		LOG_DEBUG("ServerCore: event type -> EPOLLOUT");
		io_bytes = conn->writeToFd();
		// LOG_DEBUG("ServerCore: sent bytes -> " << io_bytes);

		if (io_bytes < 0)
		{
			// LOG_WARNING("ServerCore: send failed, ");
			cleanConnection(token);
			return -1;
		}

		if (io_bytes == 0 && conn->wantsWrite())
		{
			// No es una respuesta completada ni una confirmación de
			// desconexión. Cerramos por política para evitar repetir
			// indefinidamente una escritura sin progreso.
			// LOG_WARNING("ServerCore: send made no progress");
			cleanConnection(token);
			return -1;
		}

		if (!conn->wantsWrite())
		{
			LOG_DEBUG("ServerCore: response sending finished");
			if (modifyEvent(conn->getFd(), token, EPOLLIN) < 0)
			{
				saved_error = errno;
				LOG_WARNING("ServerCore: epoll MOD failed, " << strerror(saved_error));
				cleanConnection(token);
				return -1;
			}
			cleanConnection(token);
		}
		return static_cast<int>(io_bytes);
	}
	
	return 0;
}

// Handle events associated with CGI endpoints.
void ServerCore::handleCgiEvent(epoll_event &event)
{
    const EventToken token = event.data.u64;
    const uint32_t flags = event.events;

    LOG_DEBUG("ServerCore: CGI event received ->"
        << " token: " << token
        << " flags: " << flags);

    CgiManager::DispatchResult result = cgi_.dispatchEvent(token, flags);
    LOG_DEBUG("ServerCore: CGI event dispatched ->"
        << " token: " << token
        << " result: " << result);

    // Defer CGI channel retirement to the maintenance phase.
    if (result == CgiManager::CGI_DISPATCH_RETIRE)
    {
        LOG_DEBUG("ServerCore: CGI channel pending retirement ->"
            << " token: " << token);
    }
    else if (result == CgiManager::CGI_DISPATCH_TERMINAL)
    {
        LOG_DEBUG("ServerCore: CGI execution reached terminal state ->"
            << " token: " << token);
    }
}

int ServerCore::processConnections()
{
	std::map<EventToken, Connection *>::const_iterator it;
	e_conn_state state_old;

	it = conns_.begin();
	for(; it != conns_.end(); ++it)
	{
		EventToken token = it->first;
		Connection *conn = it->second;
		if (conn->getProcessData())
		{
			while (conn->getState() != FINALIZAED 
                && conn->getState() != WAITING_CGI)
			{
				state_old = conn->getState();
				conn->advance();

				if (state_old == READING_HEADERS
					&& conn->getState() == READING_HEADERS)
					break;
				if (state_old == READING_BODY
					&& conn->getState() == READING_BODY)
					break;
			}

			if (conn->getState() == FINALIZAED)
			{
				if (modifyEvent(conn->getFd(), token, EPOLLOUT) < 0)
				{
					cleanConnection(token);
					return -1;
				}
			}

			conn->setProcessData(false);
		}
		
	}
	
	return 0;
}

// Epoll error handling
int	ServerCore::logEpollError() const 
{
	int err = errno;
	LOG_WARNING("ServerCore: epoll_ctl failed, " << strerror(err));
	
	return -1;
}

// Public Methods -------------------------------------------------------------
int ServerCore::setup() {
	LOG_INFO("setting up...");
	initSockets();
	return 0;
}

void ServerCore::timeConnections()
{
	std::map<EventToken, Connection*>::const_iterator	it;
	int		fd;
	int		timeout;							

	it = conns_.begin();
	while (it != conns_.end())
	{
		EventToken token = it->first;
		Connection *conn = it->second;
		if (conn->getInactiveSeconds() >= TIMEOUT_CONNECTION
			&& (conn->getState() == READING_HEADERS
				|| conn->getState() == READING_BODY))
		{

			fd = conn->getFd();
			timeout = conn->getInactiveSeconds();
			LOG_INFO("connection timeout -> "
				<< "fd: " << fd
				<< ", inactive time: " << timeout << "s"
			);

			++it;
			cleanConnection(token);
			
		}
		else
			++it;
	}
}

int ServerCore::run() 
{
	LOG_INFO("running...");
	struct epoll_event	events[EVENTS_MAX];
	int					event_count;
	int					saved_error;
	std::ostringstream	msg;
	

	if (signalHandler() == -1)
		return -1;
	//fd_ Serverfd_ loop
	while (!socks_.empty() && !stop_requested) 
	{
		event_count = epoll_wait(epoll_fd_, events, EVENTS_MAX, TIMEOUT_EPOLL);

		// ERROR
		if (event_count < 0)
		{
			saved_error = errno;

			// Una señal puede interrumpir epoll_wait() sin que epoll esté roto.
			if (saved_error == EINTR)
			{
				if (stop_requested)
					continue;
                #ifdef CGI_INTEGRATION_ENABLED
                if (!maintainCgi())
                    return -1;

                if (processConnections() < 0)
                    return -1;

                if (!registerCgiInterests())
                    return -1;
                #endif
				timeConnections();
				continue;
			}
		
			if (!stop_requested)
				LOG_CRITICAL("ServerCore: epoll_wait failed, " << strerror(saved_error));
			return -1;
		}
		
		// HANDLE EVENTS
		for (int i = 0; i < event_count; ++i) 
		{
			EventToken token = events[i].data.u64;
			//Endpoint endpoint = endpoints_[token];
            std::map<EventToken, Endpoint>::const_iterator it;
            it = endpoints_.find(token);
            if (it == endpoints_.end())
                continue;
			switch (it->second.type_) {
				case EP_LISTENER:
					handleSocketEvent(events[i]);
					break;
				case EP_CLIENT:
					handleConnectionEvent(events[i]);
					break;
				 case EP_CGI:
                    handleCgiEvent(events[i]);
					break;
			}
			if (stop_requested == 1)
				break;
			
		}

		if (stop_requested == 1)
			continue;

        #ifdef CGI_INTEGRATION_ENABLED
        if (!maintainCgi())
            return -1;
        #endif

		if (processConnections() < 0)
            return -1;

        #ifdef CGI_INTEGRATION_ENABLED
        // Register CGI channels created while processing connections.
        if (!registerCgiInterests())
            return -1;
        #endif
		timeConnections();
		
	}
	if (!stop_requested)
		LOG_CRITICAL("No listening ports left open. Closing server...");

    if (!shutdownServer())
        return -1;

    return 0;
}
