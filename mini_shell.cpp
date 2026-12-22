#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

struct Command {
    std::vector<std::string> arguments;
    std::string input_file;
    std::string output_file;
    bool append_output = false;
};

void tokenize(const std::string& line, std::vector<std::string>& tokens) {
    for (std::size_t i = 0; i < line.size();) {
        if (line[i] == ' ' || line[i] == '\t') {
            ++i;
        } else if (line[i] == '|') {
            tokens.emplace_back("|");
            ++i;
        } else if (line[i] == '<') {
            tokens.emplace_back("<");
            ++i;
        } else if (line[i] == '>') {
            if (i + 1 < line.size() && line[i + 1] == '>') {
                tokens.emplace_back(">>");
                i += 2;
            } else {
                tokens.emplace_back(">");
                ++i;
            }
        } else {
            const std::size_t start = i;
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' &&
                   line[i] != '|' && line[i] != '<' && line[i] != '>') {
                ++i;
            }
            tokens.emplace_back(line.substr(start, i - start));
        }
    }
}

bool parse_commands(const std::vector<std::string>& tokens,
                    std::vector<Command>& commands) {
    commands.emplace_back();

    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string& token = tokens[i];
        Command& command = commands.back();

        if (token == "|") {
            if (command.arguments.empty()) {
                std::cerr << "mini-shell: syntax error near '|'\n";
                return false;
            }
            commands.emplace_back();
        } else if (token == "<" || token == ">" || token == ">>") {
            if (i + 1 >= tokens.size() || tokens[i + 1] == "|" ||
                tokens[i + 1] == "<" || tokens[i + 1] == ">" ||
                tokens[i + 1] == ">>") {
                std::cerr << "mini-shell: expected a filename after '" << token
                          << "'\n";
                return false;
            }

            const std::string& filename = tokens[++i];
            if (token == "<") {
                command.input_file = filename;
            } else {
                command.output_file = filename;
                command.append_output = token == ">>";
            }
        } else {
            command.arguments.push_back(token);
        }
    }

    if (commands.back().arguments.empty()) {
        std::cerr << "mini-shell: syntax error: missing command\n";
        return false;
    }
    return true;
}

bool redirect_file(const Command& command) {
    if (!command.input_file.empty()) {
        const int fd = open(command.input_file.c_str(), O_RDONLY);
        if (fd == -1) {
            std::cerr << "mini-shell: " << command.input_file << ": "
                      << std::strerror(errno) << '\n';
            return false;
        }
        if (dup2(fd, STDIN_FILENO) == -1) {
            std::cerr << "mini-shell: dup2: " << std::strerror(errno) << '\n';
            close(fd);
            return false;
        }
        close(fd);
    }

    if (!command.output_file.empty()) {
        const int flags = O_WRONLY | O_CREAT |
                          (command.append_output ? O_APPEND : O_TRUNC);
        const int fd = open(command.output_file.c_str(), flags, 0666);
        if (fd == -1) {
            std::cerr << "mini-shell: " << command.output_file << ": "
                      << std::strerror(errno) << '\n';
            return false;
        }
        if (dup2(fd, STDOUT_FILENO) == -1) {
            std::cerr << "mini-shell: dup2: " << std::strerror(errno) << '\n';
            close(fd);
            return false;
        }
        close(fd);
    }
    return true;
}

bool is_builtin(const std::string& name) {
    return name == "cd" || name == "exit";
}

int run_builtin(const Command& command, bool& should_exit) {
    const std::string& name = command.arguments[0];
    if (name == "exit") {
        if (command.arguments.size() > 1) {
            std::cerr << "mini-shell: exit: too many arguments\n";
            return 1;
        }
        should_exit = true;
        return 0;
    }

    if (command.arguments.size() > 2) {
        std::cerr << "mini-shell: cd: too many arguments\n";
        return 1;
    }
    const char* destination = command.arguments.size() == 2
                                  ? command.arguments[1].c_str()
                                  : std::getenv("HOME");
    if (destination == nullptr) {
        std::cerr << "mini-shell: cd: HOME is not set\n";
        return 1;
    }
    if (chdir(destination) == -1) {
        std::cerr << "mini-shell: cd: " << destination << ": "
                  << std::strerror(errno) << '\n';
        return 1;
    }
    return 0;
}

int run_pipeline(const std::vector<Command>& commands) {
    std::vector<pid_t> children;
    int previous_read = -1;

    for (std::size_t i = 0; i < commands.size(); ++i) {
        int pipe_fds[2] = {-1, -1};
        const bool has_next = i + 1 < commands.size();
        if (has_next && pipe(pipe_fds) == -1) {
            std::cerr << "mini-shell: pipe: " << std::strerror(errno) << '\n';
            if (previous_read != -1) {
                close(previous_read);
            }
            break;
        }

        const pid_t pid = fork();
        if (pid == -1) {
            std::cerr << "mini-shell: fork: " << std::strerror(errno) << '\n';
            if (previous_read != -1) {
                close(previous_read);
            }
            if (pipe_fds[0] != -1) {
                close(pipe_fds[0]);
                close(pipe_fds[1]);
            }
            break;
        }

        if (pid == 0) {
            if (previous_read != -1 &&
                dup2(previous_read, STDIN_FILENO) == -1) {
                std::cerr << "mini-shell: dup2: " << std::strerror(errno)
                          << '\n';
                _exit(1);
            }
            if (has_next && dup2(pipe_fds[1], STDOUT_FILENO) == -1) {
                std::cerr << "mini-shell: dup2: " << std::strerror(errno)
                          << '\n';
                _exit(1);
            }

            if (previous_read != -1) {
                close(previous_read);
            }
            if (pipe_fds[0] != -1) {
                close(pipe_fds[0]);
                close(pipe_fds[1]);
            }

            if (!redirect_file(commands[i])) {
                _exit(1);
            }

            if (is_builtin(commands[i].arguments[0])) {
                bool ignored_exit = false;
                _exit(run_builtin(commands[i], ignored_exit));
            }

            std::vector<char*> argv;
            argv.reserve(commands[i].arguments.size() + 1);
            for (const std::string& argument : commands[i].arguments) {
                argv.push_back(const_cast<char*>(argument.c_str()));
            }
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            std::cerr << "mini-shell: " << argv[0] << ": "
                      << std::strerror(errno) << '\n';
            _exit(errno == ENOENT ? 127 : 126);
        }

        children.push_back(pid);
        if (previous_read != -1) {
            close(previous_read);
        }
        if (pipe_fds[1] != -1) {
            close(pipe_fds[1]);
        }
        previous_read = pipe_fds[0];
    }

    if (previous_read != -1) {
        close(previous_read);
    }

    int status = 0;
    for (const pid_t child : children) {
        int child_status = 0;
        while (waitpid(child, &child_status, 0) == -1) {
            if (errno == EINTR) {
                continue;
            }
            std::cerr << "mini-shell: waitpid: " << std::strerror(errno) << '\n';
            status = 1;
            break;
        }
        if (WIFEXITED(child_status)) {
            status = WEXITSTATUS(child_status);
        } else if (WIFSIGNALED(child_status)) {
            status = 128 + WTERMSIG(child_status);
        }
    }
    return status;
}

int execute(const std::vector<Command>& commands, bool& should_exit) {
    if (commands.size() == 1 && is_builtin(commands[0].arguments[0])) {
        if (commands[0].arguments[0] == "exit" ||
            (commands[0].input_file.empty() &&
             commands[0].output_file.empty())) {
            return run_builtin(commands[0], should_exit);
        }
    }
    return run_pipeline(commands);
}

}  // namespace

int main() {
    bool should_exit = false;
    std::string line;

    while (!should_exit) {
        std::cout << "mini-shell$ " << std::flush;
        if (!std::getline(std::cin, line)) {
            std::cout << '\n';
            break;
        }
        if (line.empty()) {
            continue;
        }

        std::vector<std::string> tokens;
        tokenize(line, tokens);
        if (tokens.empty()) {
            continue;
        }

        std::vector<Command> commands;
        if (!parse_commands(tokens, commands)) {
            continue;
        }
        execute(commands, should_exit);
    }
    return 0;
}
