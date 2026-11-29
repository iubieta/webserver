// ServerCore.hpp
// ----------------------------------------------------------------------------

#ifndef SERVER_CORE_HPP
#define SERVER_CORE_HPP

#include <sys/epoll.h>
#include <vector>

#include "Connection.hpp"
#include "ListeningSocket.hpp"
#include "ServerConfig.hpp"
#include "CgiManager.hpp"

#define EVENTS_MAX 100
#define TIMEOUT_EPOLL 500
# define TIMEOUT_CONNECTION 10.0

// Struct that associates a socket to its config
struct Listener {
	const ListeningSocket*	sock_;
	const ServerConfig*		cfg_;

	Listener(ListeningSocket* s, ServerConfig* c)
		: sock_(s), cfg_(c) {};
};

class ServerCore {
private:
	int								epoll_fd_;
	std::vector<ServerConfig>		configs_;
	std::map<int, Listener>			socks_;
	std::map<int, Connection*>		conns_;
	CgiManager						cgi_;
	size_t							next_conn_id_;
	CgiManager::EventToken			next_event_tok_;

	ServerCore(const ServerCore &other);
	ServerCore& operator=(const ServerCore &other);

	int		createEvent(int fd, uint32_t mask);
	int		modifyEvent(int fd, uint32_t mask);
	int		deleteEvent(int fd);

	void	initSockets();
	void	cleanSocket();
	void	cleanConnection(int fd);
	void	closeSockets();
	void	closeConnections();


	int		handleSocketEvent(int fd);
	int 	handleConnectionEvent(struct epoll_event &eve);
	void timeConnections();

	int processConnections();
 

	void	advanceConnections();

	int		logEpollError() const;


public:
	ServerCore(std::vector<ServerConfig> configs);
	~ServerCore();

	int	setup();
	int run();
};

#endif
