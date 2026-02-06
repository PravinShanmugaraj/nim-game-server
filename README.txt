Name: Pravin Shanmugaraj
NetID: pls96

Design Notes:
My server is designed to handle concurrent games with the extra credit.
I used fork() to handle child process and poll() to handle messages as soon as they arrive.
Global array is used to track list of players.
Signal handler is used to reap child processes and remove players from the player list.
My message parsing is designed to ensure that the message is in the proper format.
The server prints a log to STDOUT for things such as:
    - new connections
    - messages received from connections
    - message parsing errors
    - events occured during a match

Testing:
My testing was done using the rawc client that was provided.
I tested the following:
- Message formatting
- Invalid tokens in a message
- Invalid types
- All the error codes listed in the writeup
- Dropped connections during matchmaking and a live match
- Messages sent during other player's turn or while waiting for opponent to connect

Executable:
nimd can be executed in the format "./nimd <port>"
