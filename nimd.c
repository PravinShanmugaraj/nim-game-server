#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <signal.h>
#include <sys/types.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <ctype.h>

#define BACKLOG 16
#define INITIAL_PLAYERS 16
#define MAX_NAME_LEN 72
#define MAX_MSG_LEN 104
#define MAX_TOKENS 5

// message struct: contains string array and the number of tokens in the array
typedef struct {
    char **tokens;
    int num_tokens;
} message;

// player struct: contains player name, socket, pid, and whether that spot is taken in the player list
typedef struct {
    char name[MAX_NAME_LEN + 1];
    int client_id;
    int pid;
    int taken;
} player;

// global player list and current list size
static player *players;
static int player_cap = INITIAL_PLAYERS;

// signal handler safe function to print removal of player from list
void removed_message(char *name) {
    char msg[128];
    char a[] = "Removed ";
    char b[] = " from player list.\n";

    int pos = 0;

    for(int i = 0; a[i] != '\0'; i++) {
        msg[pos] = a[i];
        pos++;
    }

    for(int i = 0; name[i] != '\0'; i++) {
        msg[pos] = name[i];
        pos++;
    }

    for(int i = 0; b[i] != '\0'; i++) {
        msg[pos] = b[i];
        pos++;
    }

    write(STDOUT_FILENO, msg, pos);
}

// signal handler to reap zombie processes
// also removes players of that match from the player list
void reap(int signum) {
    int pid;
    do{
        pid = waitpid(-1, NULL, WNOHANG);
        for(int i = 0; i < player_cap; i++) {
            if(players[i].taken && players[i].pid == pid) {
                removed_message(players[i].name);
                players[i].taken = 0;
            }
        }
    }while(pid > 0);
}

// install the reap signal handler
void install_reap() {
    struct sigaction act;
    act.sa_handler = reap;
    sigemptyset(&act.sa_mask);
    act.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &act, NULL);
}

// create a listening socket on the specified port
int listen_port(char *port) {
    struct addrinfo hints, *info_list, *info;
    int sock, error;

    // initialize hints
    memset(&hints, 0, sizeof(struct addrinfo));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    // get information for socket
    error = getaddrinfo(NULL, port, &hints, &info_list);
    if(error) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(error));
        return -1;
    }

    // attempt to create a socket from info_list
    for(info = info_list; info != NULL; info = info->ai_next) {
        // attempt to create a socket
        sock = socket(info->ai_family, info->ai_socktype, info->ai_protocol);
        if(sock < 0) continue;

        // attempt to bind the socket
        error = bind(sock, info->ai_addr, info->ai_addrlen);
        if(error) {
            close(sock);
            continue;
        }

        // attempt to listen on the socket
        error = listen(sock, BACKLOG);
        if(error) {
            close(sock);
            continue;
        }

        // success
        break;
    }

    freeaddrinfo(info_list);

    // failed to bind
    if(info == NULL) {
        fprintf(stderr, "Failed to bind to %s\n", port);
        return -1;
    }

    // return the listening socket
    return sock;
}

// free a token array's tokens and the array itself
void free_message(char **msg, int num_tokens) {
    for(int i = 0; i < num_tokens; i++) {
        free(msg[i]);
    }
    free(msg);
}

// parse a message into a NGP valid set of tokens
int parse_message(message *msg, char *buf, int bytes) {
    // initialize token array and token count
    msg->tokens = malloc(MAX_TOKENS * sizeof(char*));
    if(msg->tokens == NULL) {
        return -1;
    }
    msg->num_tokens = 0;

    // given_len: length given by the message
    // len: length of token being built
    // req_tokens: expected tokens based on message type
    int given_len, len = 0, req_tokens = MAX_TOKENS;

    // main loop
    for(int i = 0; i < bytes; i++) {
        // ensures message starts with "0|"
        if(i == 0) {
            if(buf[i] != '0' || buf[i+1] != '|') {
                printf("MESSAGE ERROR: Protocol invalid\n");
                free_message(msg->tokens, msg->num_tokens);
                return -1;
            }
        // ensures length is two digits followed by "|"
        }else if(i == 2) {
            if((!isdigit(buf[i])) || (!isdigit(buf[i+1])) || buf[i+2] != '|') {
                printf("MESSAGE ERROR: Length invalid\n");
                free_message(msg->tokens, msg->num_tokens);
                return -1;
            }
        // ensures type code is 4 uppercase letters
        }else if(i == 5) {
            if((!isupper(buf[i])) || (!isupper(buf[i+1])) || (!isupper(buf[i+2])) || (!isupper(buf[i+3])) || buf[i+4] != '|') {
                printf("MESSAGE ERROR: Type invalid\n");
                free_message(msg->tokens, msg->num_tokens);
                return -1;
            }
        // ensures that the associated fields are appropriate for MOVE or OPEN
        }else if(i >= 10) {
            if(strcmp(msg->tokens[2], "OPEN") == 0) {
                if(buf[i] == '|' && i != bytes - 1) {
                    printf("MESSAGE ERROR: Invalid field for OPEN\n");
                    free_message(msg->tokens, msg->num_tokens);
                    return -1;
                }
            }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                if((!isdigit(buf[i])) && buf[i] != '|') {
                    printf("MESSAGE ERROR: Invalid field for MOVE\n");
                    free_message(msg->tokens, msg->num_tokens);
                    return -1;
                }
            }
        }
        // reached end of token
        if(buf[i] == '|') {
            buf[i] = '\0';
            // if token is not empty
            if(len > 0) {
                // if we already had the required amount of tokens, message is too long
                if(msg->num_tokens == req_tokens) {
                    printf("MESSAGE ERROR: Too many tokens\n");
                    free_message(msg->tokens, msg->num_tokens);
                    return -1;
                }
                // create and store token
                char *token = malloc(len + 1);
                if(token == NULL) {
                    free_message(msg->tokens, msg->num_tokens);
                    return -1;
                }
                memcpy(token, &buf[i - len], len + 1);
                msg->tokens[msg->num_tokens] = token;
                msg->num_tokens++;

                // if we have the length token, check to ensure its in range
                // set given_len
                if(msg->num_tokens == 2) {
                    given_len = atoi(token);
                    if(given_len < 5 || given_len > 99) {
                        printf("MESSAGE ERROR: Length out of range\n");
                        free_message(msg->tokens, msg->num_tokens);
                        return -1;
                    }
                    if(bytes - 5 != given_len) {
                        printf("MESSAGE ERROR: Incorrect length\n");
                        free_message(msg->tokens, msg->num_tokens);
                        return -1;
                    }

                // if we have the type token, ensure its a valid type to be sent by client
                // set req_tokens
                }else if(msg->num_tokens == 3) {
                    if(strcmp(msg->tokens[2], "OPEN") != 0 && strcmp(msg->tokens[2], "MOVE") != 0) {
                        printf("MESSAGE ERROR: Type invalid\n");
                        free_message(msg->tokens, msg->num_tokens);
                        return -1;
                    }
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        req_tokens = 4;
                    }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        req_tokens = 5;
                    }
                }
                len = 0;
                continue;

            //token was empty
            }else {
                printf("MESSAGE ERROR: Empty token\n");
                free_message(msg->tokens, msg->num_tokens);
                return -1;
            }
        }
        len++;
    }

    // not enough tokens for given type
    if(msg->num_tokens != req_tokens) {
        printf("MESSAGE ERROR: Too few tokens\n");
        free_message(msg->tokens, msg->num_tokens);
        return -1;
    }

    // success
    return 0;
}

// handles a match of nim
void nim_game(player *player_1, player *player_2) {
    // board array
    int board[] = {1, 3, 5, 7, 9};
    // message buffer and player output buffers
    char buf[MAX_MSG_LEN], p1buf[MAX_MSG_LEN], p2buf[MAX_MSG_LEN];
    int bytes;
    // tracks current turn
    int curr_player = 1;
    // wait for input from either player
    struct pollfd pfds[2] = {
        {player_1->client_id, POLLIN, 0},
        {player_2->client_id, POLLIN, 0}
    };

    printf("[%s vs %s] MATCH START.\n", player_1->name, player_2->name);

    // send NAME to both players
    sprintf(p1buf, "0|%02d|NAME|1|%s|", (int) (8 + strlen(player_2->name)), player_2->name);
    write(player_1->client_id, p1buf, strlen(p1buf));
    sprintf(p2buf, "0|%02d|NAME|2|%s|", (int) (8 + strlen(player_1->name)), player_1->name);
    write(player_2->client_id, p2buf, strlen(p2buf));

    // main turn loop
    while(1) {
        // Player 1 turn
        if(curr_player == 1) {
            printf("[%s vs %s] %s's turn.\n", player_1->name, player_2->name, player_1->name);

            // reset buffers and initialize message struct
            memset(buf, 0, MAX_MSG_LEN);
            memset(p1buf, 0, MAX_MSG_LEN);
            memset(p2buf, 0, MAX_MSG_LEN);
            message *msg = malloc(sizeof(message));

            // send PLAY to both players
            sprintf(p1buf, "0|17|PLAY|1|%d %d %d %d %d|", board[0], board[1], board[2], board[3], board[4]);
            sprintf(p2buf, "0|17|PLAY|1|%d %d %d %d %d|", board[0], board[1], board[2], board[3], board[4]);

            write(player_1->client_id, p1buf, strlen(p1buf));
            write(player_2->client_id, p2buf, strlen(p2buf));
            memset(p1buf, 0, MAX_MSG_LEN);
            memset(p2buf, 0, MAX_MSG_LEN);

            // second loop to wait for player input
            // wait for input from either player
            // if non-current player sends a message, either send Impatient or close the connection depending on message
            while(1) {
                memset(buf, 0, MAX_MSG_LEN);
                int ready = poll(pfds, 2, -1);
                if(ready < 0) {
                    perror("poll");
                    free(msg);
                    return;
                }
                // if other player sends input handle it
                if(pfds[1].revents) {
                    bytes = read(player_2->client_id, buf, MAX_MSG_LEN);
                    // player disconnected
                    if(bytes <= 0) {
                        printf("[%s vs %s] %s disconnected.\n", player_1->name, player_2->name, player_2->name);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free(msg);
                        return;
                    }
                    printf("[%s vs %s] MESSAGE FROM %s: %s\n", player_1->name, player_2->name, player_2->name, buf);
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        printf("[%s vs %s] Invalid message from %s, closing connection.\n", player_1->name, player_2->name, player_2->name);
                        write(player_2->client_id, "0|16|FAIL|10 Invalid|", 21);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free(msg);
                        return;
                    }
                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        printf("[%s vs %s] Second OPEN attempt by %s, closing connection.\n", player_1->name, player_2->name, player_2->name);
                        write(player_2->client_id, "0|21|FAIL|23 Already Open|", 26);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        return;

                    //out of turn move
                    }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        printf("[%s vs %s] %s attempted move out of turn.\n", player_1->name, player_2->name, player_2->name);
                        write(player_2->client_id, "0|19|FAIL|31 Impatient|", 23);
                        free_message(msg->tokens, msg->num_tokens);
                    }
                // if current player sends input
                }else if(pfds[0].revents) {
                    bytes = read(player_1->client_id, buf, MAX_MSG_LEN);
                    // player disconnected
                    if(bytes <= 0) {
                        printf("[%s vs %s] %s disconnected.\n", player_1->name, player_2->name, player_1->name);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free(msg);
                        return;
                    }
                    printf("[%s vs %s] MESSAGE FROM %s: %s\n", player_1->name, player_2->name, player_1->name, buf);
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        printf("[%s vs %s] Invalid message from %s, closing connection.\n", player_1->name, player_2->name, player_1->name);
                        write(player_1->client_id, "0|16|FAIL|10 Invalid|", 21);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free(msg);
                        return;
                    }
                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        printf("[%s vs %s] Second OPEN attempt by %s, closing connection.\n", player_1->name, player_2->name, player_1->name);
                        write(player_1->client_id, "0|21|FAIL|23 Already Open|", 26);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        return;
                    // handle MOVE
                    }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        int pile = atoi(msg->tokens[3]);
                        int remove = atoi(msg->tokens[4]);
                        // pile out of range
                        if(pile < 0 || pile > 4) {
                            printf("[%s vs %s] %s selected invalid pile.\n", player_1->name, player_2->name, player_1->name);
                            write(player_1->client_id, "0|19|FAIL|32 Pile Index|", 24);
                            free_message(msg->tokens, msg->num_tokens);
                            continue;
                        }
                        // remove out of range
                        if(remove < 1 || remove > board[pile]) {
                            printf("[%s vs %s] %s attempted to remove invalid number of stones.\n", player_1->name, player_2->name, player_1->name);
                            write(player_1->client_id, "0|17|FAIL|33 Quantity|", 22);
                            free_message(msg->tokens, msg->num_tokens);
                            continue;
                        }
                        printf("[%s vs %s] Removing %d stones from pile %d.\n", player_1->name, player_2->name, remove, pile);
                        board[pile] -= remove;
                        // match end
                        if(board[0] == 0 && board[1] == 0 && board[2] == 0 && board[3] == 0 && board[4] == 0) {
                            printf("[%s vs %s] %s wins.\n", player_1->name, player_2->name, player_2->name);
                            write(player_1->client_id, "0|18|OVER|2|0 0 0 0 0||", 23);
                            write(player_2->client_id, "0|18|OVER|2|0 0 0 0 0||", 23);
                            free_message(msg->tokens, msg->num_tokens);
                            free(msg);
                            return;
                        }
                        free_message(msg->tokens, msg->num_tokens);
                        break;
                    }
                }
            }
            free(msg);
            curr_player = 2;
        // player 2 turn
        }else if(curr_player == 2) {
            printf("[%s vs %s] %s's turn.\n", player_1->name, player_2->name, player_2->name);

            // reset buffers
            memset(buf, 0, MAX_MSG_LEN);
            memset(p1buf, 0, MAX_MSG_LEN);
            memset(p2buf, 0, MAX_MSG_LEN);
            message *msg = malloc(sizeof(message));

            // send PLAY to both players
            sprintf(p1buf, "0|17|PLAY|2|%d %d %d %d %d|", board[0], board[1], board[2], board[3], board[4]);
            sprintf(p2buf, "0|17|PLAY|2|%d %d %d %d %d|", board[0], board[1], board[2], board[3], board[4]);

            write(player_1->client_id, p1buf, strlen(p1buf));
            write(player_2->client_id, p2buf, strlen(p2buf));
            memset(p1buf, 0, MAX_MSG_LEN);
            memset(p2buf, 0, MAX_MSG_LEN);

            // second loop to wait for player input
            while(1) {
                memset(buf, 0, MAX_MSG_LEN);
                int ready = poll(pfds, 2, -1);
                if(ready < 0) {
                    perror("poll");
                    free(msg);
                    return;
                }
                // handle other player input
                if(pfds[0].revents) {
                    bytes = read(player_1->client_id, buf, MAX_MSG_LEN);
                    // disconnected
                    if(bytes <= 0) {
                        printf("[%s vs %s] %s disconnected.\n", player_1->name, player_2->name, player_1->name);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free(msg);
                        return;
                    }
                    printf("[%s vs %s] MESSAGE FROM %s: %s\n", player_1->name, player_2->name, player_1->name, buf);
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        printf("[%s vs %s] Invalid message from %s, closing connection.\n", player_1->name, player_2->name, player_1->name);
                        write(player_1->client_id, "0|16|FAIL|10 Invalid|", 21);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free(msg);
                        return;
                    }
                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        printf("[%s vs %s] Second OPEN attempt by %s, closing connection.\n", player_1->name, player_2->name, player_1->name);
                        write(player_1->client_id, "0|21|FAIL|23 Already Open|", 26);
                        sprintf(p2buf, "0|25|OVER|2|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_2->client_id, p2buf, strlen(p2buf));
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        return;
                    // move out of turn
                    }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        printf("[%s vs %s] %s attempted move out of turn.\n", player_1->name, player_2->name, player_1->name);
                        write(player_1->client_id, "0|19|FAIL|31 Impatient|", 23);
                        free_message(msg->tokens, msg->num_tokens);
                    }
                //handle current player input
                }else if(pfds[1].revents) {
                    bytes = read(player_2->client_id, buf, MAX_MSG_LEN);
                    // disconnected
                    if(bytes <= 0) {
                        printf("[%s vs %s] %s disconnected.\n", player_1->name, player_2->name, player_2->name);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free(msg);
                        return;
                    }
                    printf("[%s vs %s] MESSAGE FROM %s: %s\n", player_1->name, player_2->name, player_2->name, buf);
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        printf("[%s vs %s] Invalid message from %s, closing connection.\n", player_1->name, player_2->name, player_2->name);
                        write(player_2->client_id, "0|16|FAIL|10 Invalid|", 21);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free(msg);
                        return;
                    }
                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        printf("[%s vs %s] Second OPEN attempt by %s, closing connection.\n", player_1->name, player_2->name, player_2->name);
                        write(player_2->client_id, "0|21|FAIL|23 Already Open|", 26);
                        sprintf(p1buf, "0|25|OVER|1|%d %d %d %d %d|Forfeit|", board[0], board[1], board[2], board[3], board[4]);
                        write(player_1->client_id, p1buf, strlen(p1buf));
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        return;
                    // handle MOVE
                    }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        int pile = atoi(msg->tokens[3]);
                        int remove = atoi(msg->tokens[4]);
                        // pile out of range
                        if(pile < 0 || pile > 4) {
                            printf("[%s vs %s] %s selected invalid pile.\n", player_1->name, player_2->name, player_2->name);
                            write(player_2->client_id, "0|19|FAIL|32 Pile Index|", 24);
                            free_message(msg->tokens, msg->num_tokens);
                            continue;
                        }
                        // remove out of range
                        if(remove < 1 || remove > board[pile]) {
                            printf("[%s vs %s] %s attempted to remove invalid number of stones.\n", player_1->name, player_2->name, player_2->name);
                            write(player_2->client_id, "0|17|FAIL|33 Quantity|", 22);
                            free_message(msg->tokens, msg->num_tokens);
                            continue;
                        }
                        printf("[%s vs %s] Removing %d stones from pile %d.\n", player_1->name, player_2->name, remove, pile);
                        board[pile] -= remove;
                        // match end
                        if(board[0] == 0 && board[1] == 0 && board[2] == 0 && board[3] == 0 && board[4] == 0) {
                            printf("[%s vs %s] %s wins.\n", player_1->name, player_2->name, player_1->name);
                            write(player_1->client_id, "0|18|OVER|1|0 0 0 0 0||", 23);
                            write(player_2->client_id, "0|18|OVER|1|0 0 0 0 0||", 23);
                            free_message(msg->tokens, msg->num_tokens);
                            free(msg);
                            return;
                        }
                        free_message(msg->tokens, msg->num_tokens);
                        break;
                    }
                }
            }
            free(msg);
            curr_player = 1;
        }
    }
}


int main(int argc, char **argv) {

    // install handler for SIGCHLD
    install_reap();

    // message buffer
    char buf[MAX_MSG_LEN];
    int bytes;

    // initialize player list
    players = malloc(INITIAL_PLAYERS * sizeof(player));
    if(players == NULL) {
        fprintf(stderr, "Failed to allocate player list\n");
        exit(EXIT_FAILURE);
    }
    for(int i = 0; i < INITIAL_PLAYERS; i++) {
        players[i].taken = 0;
    }
    int num_players = 0;

    // invalid arguments
    if(argc != 2) {
        fprintf(stderr, "Usage: %s <port>\n", argv[0]);
        free(players);
        exit(EXIT_FAILURE);
    }

    // open listening socket
    int sock = listen_port(argv[1]);
    if(sock < 0) {
        fprintf(stderr, "Failed to listen on port %s\n", argv[1]);
        free(players);
        exit(EXIT_FAILURE);
    }

    printf("Server listening on port %s...\n", argv[1]);

    // main server loop
    while(1) {

        // reset buffer
        memset(buf, 0, MAX_MSG_LEN);

        // players being matched
        player *player_1, *player_2;

        // accept first player
        int client_1 = accept(sock, NULL, NULL);

        if(client_1 < 0) {
            continue;
        }

        printf("CONNECTION OPENED...\n");

        //dropped connection
        bytes = read(client_1, buf, MAX_MSG_LEN);
        if(bytes <= 0) {
            printf("Failed to read, connection closed.\n");
            close(client_1);
            continue;
        }

        printf("MESSAGE FROM NEW CONNECTION: %s\n", buf);

        // allocate message struct
        message *msg = malloc(sizeof(message));
        if(msg == NULL) {
            close(client_1);
            continue;
        }
        // invalid message
        if(parse_message(msg, buf, bytes) == -1) {
            write(client_1, "0|16|FAIL|10 Invalid|", 21);
            close(client_1);
            printf("Invalid message, connection closed.\n");
            free(msg);
            continue;
        }

        // handle OPEN
        if(strcmp(msg->tokens[2], "OPEN") == 0) {
            // name too long
            if(strlen(msg->tokens[3]) > MAX_NAME_LEN) {
                write(client_1, "0|18|FAIL|21 Long Name|", 23);
                close(client_1);
                printf("Long name, connection closed.\n");
                free_message(msg->tokens, msg->num_tokens);
                free(msg);
                continue;
            }
            printf("Match request from %s.\n", msg->tokens[3]);

            // check if name is taken
            int in_use = 0;
            for(int i = 0; i < player_cap; i++) {
                if(players[i].taken && strcmp(players[i].name, msg->tokens[3]) == 0) {
                    write(client_1, "0|24|FAIL|22 Already Playing|", 29);
                    close(client_1);
                    printf("Name already in use, connection closed.\n");
                    free_message(msg->tokens, msg->num_tokens);
                    free(msg);
                    in_use = 1;
                    break;
                }
            }
            if(in_use) {
                continue;
            }
            // send WAIT
            write(client_1, "0|05|WAIT|", 10);
            printf("%s waiting for opponent...\n", msg->tokens[3]);

            // add player to player list
            int found = 0;
            for(int i = 0; i < player_cap; i++) {
                if(!players[i].taken) {
                    strcpy(players[i].name, msg->tokens[3]);
                    players[i].client_id = client_1;
                    players[i].taken = 1;
                    found = 1;
                    player_1 = &players[i];
                    printf("Added %s to player list.\n", players[i].name);
                    break;
                }
            }
            // resize player list if needed
            if(!found) {
                player_cap *= 2;
                players = realloc(players, player_cap * sizeof(player));
                if(players == NULL) {
                    fprintf(stderr, "Failed to realloc player list\n");
                    free_message(msg->tokens, msg->num_tokens);
                    free(msg);
                    exit(EXIT_FAILURE);
                }
                strcpy(players[num_players].name, msg->tokens[3]);
                players[num_players].client_id = client_1;
                players[num_players].taken = 1;
            }
        // MOVE before game started
        }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
            write(client_1, "0|20|FAIL|24 Not Playing|", 25);
            printf("MOVE attempt before game start, connection closed.\n");
            close(client_1);
            free_message(msg->tokens, msg->num_tokens);
            free(msg);
            continue;
        }

        // waits for input from listening socket or player 1
        struct pollfd pfds_1[3] = {
            {sock, POLLIN, 0},
            {client_1, POLLIN, 0},
        };

        int client_2;
        int disconnected = 0;

        free_message(msg->tokens, msg->num_tokens);

        // loop for finding second player
        while(1){
            memset(buf, 0, MAX_MSG_LEN);
            // handles input from player 1 while waiting for new connection
            do{
                int ready = poll(pfds_1, 2, -1);
                if(ready < 0) {
                    perror("poll");
                    continue;
                }
                // handle player 1 input
                if(pfds_1[1].revents) {
                    bytes = read(client_1, buf, MAX_MSG_LEN);
                    // disconnected
                    if(bytes <= 0) {
                        printf("%s disconnected while waiting.\n", player_1->name);
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free(msg);
                        break;
                    }
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        write(client_1, "0|16|FAIL|10 Invalid|", 21);
                        close(client_1);
                        printf("Invalid message, connection closed.\n");
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free(msg);
                        break;
                    }

                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        write(client_1, "0|21|FAIL|23 Already Open|", 26);
                        printf("Second OPEN attempt, connection closed.\n");
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        break;
                    }

                    // MOVE before game start
                    if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        write(client_1, "0|20|FAIL|24 Not Playing|", 25);
                        printf("MOVE attempt before game start, connection closed.\n");
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        break;
                    }
                }
            }while(!pfds_1[0].revents);

            // player 1 disconnected
            if(disconnected) {
                break;
            }

            // accept second player
            client_2 = accept(sock, NULL, NULL);
            if(client_2 < 0) {
                continue;
            }

            printf("CONNECTION OPENED...\n");

            // wait for input from first or second player
            struct pollfd pfds_2[2] = {
                {client_2, POLLIN, 0},
                {client_1, POLLIN, 0}
            };

            // handles input from player 1 while waiting for input from player 2
            do{
                int ready = poll(pfds_2, 2, -1);
                if(ready < 0) {
                    perror("poll");
                    close(client_2);
                    continue;
                }

                // handle player 1 input
                if(pfds_2[1].revents) {
                    bytes = read(client_1, buf, MAX_MSG_LEN);
                    //disconnected
                    if(bytes <= 0) {
                        printf("%s disconnected while waiting.\n", player_1->name);
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free(msg);
                        break;
                    }
                    // invalid message
                    if(parse_message(msg, buf, bytes) == -1) {
                        write(client_1, "0|16|FAIL|10 Invalid|", 21);
                        close(client_1);
                        printf("Invalid message, connection closed.\n");
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free(msg);
                        break;
                    }

                    // second OPEN attempt
                    if(strcmp(msg->tokens[2], "OPEN") == 0) {
                        write(client_1, "0|21|FAIL|23 Already Open|", 26);
                        printf("Second OPEN attempt, connection closed.\n");
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        break;
                    }

                    // MOVE before game start
                    if(strcmp(msg->tokens[2], "MOVE") == 0) {
                        write(client_1, "0|20|FAIL|24 Not Playing|", 25);
                        printf("MOVE attempt before game start, connection closed.\n");
                        close(client_1);
                        for(int i = 0; i < player_cap; i++) {
                            if(players[i].taken && players[i].name == player_1->name) {
                                printf("Removed %s from player list.\n", players[i].name);
                                players[i].taken = 0;
                                break;
                            }
                        }
                        disconnected = 1;
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        break;
                    }
                }
            }while(!pfds_2[0].revents);

            // player 1 disconnected
            if(disconnected) {
                close(client_2);
                break;
            }

            bytes = read(client_2, buf, MAX_MSG_LEN);

            // dropped connection
            if(bytes <= 0) {
                printf("Failed to read, connection closed.\n");
                close(client_2);
                continue;
            }

            printf("MESSAGE FROM NEW CONNECTION: %s\n", buf);

            // invalid message
            if(parse_message(msg, buf, bytes) == -1) {
                write(client_2, "0|16|FAIL|10 Invalid|", 21);
                close(client_2);
                printf("Invalid message, connection closed.\n");
                continue;
            }

            // second OPEN attempt
            if(strcmp(msg->tokens[2], "OPEN") == 0) {
                // name too long
                if(strlen(msg->tokens[3]) > MAX_NAME_LEN) {
                    write(client_2, "0|18|FAIL|21 Long Name|", 23);
                    close(client_2);
                    printf("Long name, connection closed.\n");
                    free_message(msg->tokens, msg->num_tokens);
                    continue;
                }
                printf("Match request from %s.\n", msg->tokens[3]);

                // name already taken
                int in_use = 0;
                for(int i = 0; i < player_cap; i++) {
                    if(players[i].taken && strcmp(players[i].name, msg->tokens[3]) == 0) {
                        write(client_2, "0|24|FAIL|22 Already Playing|", 29);
                        close(client_2);
                        printf("Name already in use, connection closed.\n");
                        free_message(msg->tokens, msg->num_tokens);
                        in_use = 1;
                        break;
                    }
                }
                if(in_use) {
                    continue;
                }
                write(client_2, "0|05|WAIT|", 10);
                printf("%s waiting for opponent...\n", msg->tokens[3]);

                // add player to player list
                int found = 0;
                for(int i = 0; i < player_cap; i++) {
                    if(!players[i].taken) {
                        strcpy(players[i].name, msg->tokens[3]);
                        players[i].client_id = client_2;
                        players[i].taken = 1;
                        found = 1;
                        player_2 = &players[i];
                        printf("Added %s to player list.\n", players[i].name);
                        break;
                    }
                }

                // resize player list if needed
                if(!found) {
                    player_cap *= 2;
                    players = realloc(players, player_cap * sizeof(player));
                    if(players == NULL) {
                        fprintf(stderr, "Failed to realloc player list\n");
                        free_message(msg->tokens, msg->num_tokens);
                        free(msg);
                        exit(EXIT_FAILURE);
                    }
                    strcpy(players[num_players].name, msg->tokens[3]);
                    players[num_players].client_id = client_2;
                    players[num_players].taken = 1;
                }
            // move before game start
            }else if(strcmp(msg->tokens[2], "MOVE") == 0) {
                write(client_2, "0|20|FAIL|24 Not Playing|", 25);
                printf("MOVE attempt before game start, connection closed.\n");
                close(client_2);
                free_message(msg->tokens, msg->num_tokens);
                continue;
            }
            break;
        }

        // player 1 disconnected
        if(disconnected) {
            continue;
        }

        free_message(msg->tokens, msg->num_tokens);
        free(msg);

        printf("STARTING MATCH: %s vs %s\n", player_1->name, player_2->name);

        // create child process for match
        pid_t pid = fork();

        // child process:
        // close listening socket
        // plays the match and closes clients after
        // free player list in child
        // exit
        if(pid == 0) {
            close(sock);
            nim_game(player_1, player_2);
            close(client_1);
            close(client_2);
            printf("[%s vs %s] MATCH END.\n", player_1->name, player_2->name);
            free(players);
            exit(EXIT_SUCCESS);
        // parent process:
        // set the pid of the child process for the matched players
        // close their sockets in parent
        }else if(pid > 0) {
            for(int i = 0; i < player_cap; i++) {
                if(players[i].name == player_1->name) {
                    players[i].pid = pid;
                }
                if(players[i].name == player_2->name) {
                    players[i].pid = pid;
                }
            }
            close(client_1);
            close(client_2);
        }else {
            perror("fork");
        }
    }
}