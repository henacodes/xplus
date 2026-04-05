#include <iostream>
#include <string>
#include <map>
#include <functional>
#include <utility>
#include <vector>
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <cstring>
#include <format>
#include <unistd.h>
#include <arpa/inet.h>
#include <algorithm>
#include <sstream>
#include <chrono>
#include <format>


#define PORT "5000"

int listen(int sockfd, int max);


using Json = std::map<std::string, std::string>;



enum class StatusCode : int {
    OK           = 200,
    MOVED        = 301,
    BAD_REQUEST  = 400,
    NOT_FOUND    = 404,
    SERVER_ERROR = 500
};

std::string status_code_to_string(StatusCode code) {
    switch (code) {
        case StatusCode::OK:           return "200 OK";
        case StatusCode::MOVED:        return "301 Moved Permanently";
        case StatusCode::BAD_REQUEST:  return "400 Bad Request";
        case StatusCode::NOT_FOUND:    return "404 Not Found";
        case StatusCode::SERVER_ERROR: return "500 Internal Server Error";
        default:                       return "Unknown Status";
    }
}

class Request {
public:
    Json body;
    Json headers;
    std::string path_only;
    std::string query_string;

    std::string content_type;
    std::string method;

    void print_request() {
        std::cout << "--- Request Object ---" << std::endl;
        std::cout << "Method: " <<  this ->method << std::endl;
        std::cout << "Content-Type: " << this ->content_type << std::endl;
        std::cout << "Path: " << this->path_only << std::endl;
        std::cout << "Query: " << this->query_string << std::endl;

        std::cout << "Headers: " << std::endl;
        for (const auto& [key, value] : this -> headers) {
            std::cout << "  " << key << ": " << value << std::endl;
        }

        std::cout << "Body: " << std::endl;
        for (const auto& [key, value] : this -> body) {
            std::cout << "  " << key << ": " << value << std::endl;
        }
        std::cout << "----------------------" << std::endl;
    }

};

class Response {
    int client_fd;



    void send_http_response(int socket_fd,
                          StatusCode status,
                          const std::string& body,
                          const std::string& content_type = "text/plain", // Default to plain text
                          const Json& extra_headers = {}
                          ) {
        // 1. Build the status line
        std::string response = "HTTP/1.1 " + status_code_to_string(status) + "\r\n";

        // 2. Add standard Mandatory Headers
        response += "Content-Type: " + content_type + "\r\n";
        response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        response += "Connection: keep-alive\r\n"; //

        // 3. Add Custom Headers (from the json)
        for (const auto& [key, value] : extra_headers) {
            response += key + ": " + value + "\r\n";
        }

        // the header/body separator
        response += "\r\n";

        // 5. Append the body
        response += body;

        // 6. by looping we make sure all the bytes are sent
        const char* data_ptr = response.c_str();
        size_t total_to_send = response.size();
        size_t total_sent = 0;

        while (total_sent < total_to_send) {

            // send string part starting from the last sent memory position to maximal the remaining bits
            ssize_t sent = send(socket_fd, data_ptr + total_sent, total_to_send - total_sent, 0);
            if (sent == -1) {
                if (errno == EINTR) continue; // Interrupted, try again
                perror("send failed");
                return;
            }
            total_sent += sent;
        }
    }


public:

    Json headers;
    void send_back (std::string *text) {

        send_http_response(client_fd, StatusCode::OK, *text );

        close(client_fd);
    }
    Response(int fd): client_fd(fd){}
};
using Middleware = std::function<void(Request, Response)>;

class Route {
public:
    std::string method;
    std::string path;
    Middleware handler;
};


class App {


    std::vector<Route> routes;

    int status, sockfd, new_fd;
    int yes = 1;
    addrinfo hints = {}, *server_addr_info;
    sockaddr_storage client_addr;
    socklen_t addr_size;


public:
    void get( std::string path,Middleware handler) {
        this -> routes.push_back(Route { "GET", std::move(path),  std::move(handler)});
    }





    App () {
        // configure the socket connection
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;

        // if setting up the socket address linked list fails, exit the program
        if ((status = getaddrinfo(NULL, PORT, &hints, &server_addr_info)) != 0) {
            perror("Failed to configure the socket address info");
            exit(1);
        }

        // set up for file descriptor for communication
        sockfd = socket(server_addr_info->ai_family, server_addr_info->ai_socktype, server_addr_info->ai_protocol);

        // if socket establishment fails, exit
        if (sockfd == -1) {
            perror("server: Establishing socket failed");
            exit(1);
        }

        // configure the socket to be reused
        if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(int)) == -1) {
            perror("Failed to make the socket reusable");
            exit(1);
        }

        // bind the socket to the IP and port
        if (bind(sockfd, server_addr_info->ai_addr, server_addr_info->ai_addrlen) == -1) {
            perror("server: failed to bind the socket");
            exit(1);
        }

    }



    void start() {
        if (listen(sockfd, 10) == -1) {
            std::cerr << std::format("Error: Failed to listen on port {}: {}\n", PORT, std::strerror(errno));
            exit(1);
        }

        std::cout << "Server: waiting for connections on port " << PORT << std::endl;

        while(true) {
            addr_size = sizeof client_addr;
            new_fd = accept(sockfd, (sockaddr *)&client_addr, &addr_size);

            if (new_fd == -1) {
                perror("Failed to accept the server handshake");
                continue;
            }

            std::cout << "Server: got connection!" << std::endl;

            std::string request_data;
            char buffer[4096];
            while (true) {
                ssize_t bytes_received = recv(new_fd, buffer, sizeof(buffer) - 1, 0);
                if (bytes_received <= 0) break;

                buffer[bytes_received] = '\0';
                request_data.append(buffer, bytes_received);

                // Stop once we have the full header
                if (request_data.find("\r\n\r\n") != std::string::npos) break;
            }

            if (!request_data.empty()) {
                Request req = parse_raw_request(request_data);
                req.print_request();
                std::cout << "Current registered paths \n";

                for ( int i = 0; i < routes.size(); i++ ) {
                    std::string route_path = routes[i].path;
                    std::cout << route_path << std::endl;
                    bool request_matches = route_path == req.path_only;
                    if (request_matches) {
                        Response res = Response{ new_fd};
                        routes[i].handler(req, res);
                    }

                }
            }

            if (new_fd != -1) {
                char ip_str[INET6_ADDRSTRLEN]; // Buffer to hold the IP string

                std::cout << std::format("Connection from {} on port {}\n", ip_str, PORT);
            }

        }


    }

private:
    Request parse_raw_request(const std::string& raw_data) {
        Request req;

        // 1. Split Request Line, Headers, and Body
        size_t header_end = raw_data.find("\r\n\r\n");
        std::string header_section = raw_data.substr(0, header_end);
        std::string body_section = (header_end != std::string::npos) ? raw_data.substr(header_end + 4) : "";

        std::stringstream ss(header_section);
        std::string line;

        // 2. Parse the First Line (Method, Path, Query)
        if (std::getline(ss, line)) {
            std::stringstream first_line_ss(line);
            std::string full_path;
            first_line_ss >> req.method >> full_path;

            size_t query_pos = full_path.find('?');
            if (query_pos != std::string::npos) {
                req.path_only = full_path.substr(0, query_pos);
                req.query_string = full_path.substr(query_pos + 1);
            } else {
                req.path_only = full_path;
            }
        }

        // 3. Parse Headers (Key: Value)
        while (std::getline(ss, line) && line != "\r") {
            size_t colon_pos = line.find(": ");
            if (colon_pos != std::string::npos) {
                std::string key = line.substr(0, colon_pos);
                std::string value = line.substr(colon_pos + 2);
                // Remove trailing \r if present
                if (!value.empty() && value.back() == '\r') value.pop_back();

                req.headers[key] = value;
                if (key == "Content-Type") req.content_type = value;
            }
        }

        // 4. Handle Body (Simple Example: Only if not empty)
        if (!body_section.empty()) {
            // Since you're using a Map for Json, this assumes key=value format
            // or you will need to insert your JSON library parser here.
            req.body["raw_body"] = body_section;
        }

        return req;
    }


};





int main() {

    App app = App{};

    app.get("/posts", [](Request req, Response res) {

        std::string res_text = "Hello from handler function";

        res.send_back(&res_text);

    });

    app.start();

    return 0;
}



