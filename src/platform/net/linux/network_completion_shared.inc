// The ready list, the posted stack and the completions poll returns, the same for the io_uring loop (network.cpp) and
// Android's epoll loop (../android/network.cpp); each includes it inside namespace maicord after its net_detail block.

namespace {

void ready_append(NetworkLoop* loop, NetworkOperation* operation) noexcept {
    operation->next = nullptr;
    if (loop->ready_tail) {
        loop->ready_tail->next = operation;
    } else {
        loop->ready_head = operation;
    }
    loop->ready_tail = operation;
}

NetworkOperation* ready_pop(NetworkLoop* loop) noexcept {
    NetworkOperation* operation = loop->ready_head;
    if (operation) {
        loop->ready_head = operation->next;
        if (!loop->ready_head) loop->ready_tail = nullptr;
        operation->next = nullptr;
    }
    return operation;
}

// Moves what other threads posted to the ready list, oldest first.
void drain_posted(NetworkLoop* loop) noexcept {
    // The exchange is a locked write: a poll with nothing posted only reads.
    if (!__atomic_load_n(&loop->posted, __ATOMIC_ACQUIRE)) return;
    NetworkOperation* stack = __atomic_exchange_n(&loop->posted, nullptr, __ATOMIC_ACQUIRE);
    NetworkOperation* reversed = nullptr;
    while (stack) {
        NetworkOperation* next = stack->next;
        stack->next = reversed;
        reversed = stack;
        stack = next;
    }
    while (reversed) {
        NetworkOperation* next = reversed->next;
        ready_append(loop, reversed);
        reversed = next;
    }
}

void translate_connection(NetworkOperation* operation, NetworkPollResult* result) noexcept {
    auto* connection = static_cast<NetworkConnection*>(operation->owner);
    NetworkCompletion& completion = result->completion;
    completion.connection = connection;
    // Windows: the packet's key and the operation's generation both match the owner's current incarnation.
    completion.stale = !connection || operation->generation != connection->generation;
    if (completion.stale) return;
    switch (operation->kind) {
    case NetworkOperationKind::connect:
        connection->connect_pending = false;
        connection->state = operation->succeeded ? NetworkConnectionState::connected : NetworkConnectionState::failed;
        break;
    case NetworkOperationKind::receive:
        connection->receive_pending = false;
        if (!operation->succeeded) {
            connection->state = NetworkConnectionState::failed;
        } else if (operation->transferred == 0) {
            connection->state = NetworkConnectionState::peer_closed;
        }
        break;
    case NetworkOperationKind::send:
        connection->send_pending = false;
        if (!operation->succeeded) connection->state = NetworkConnectionState::failed;
        break;
    default: break;
    }
}

// The completion poll returns for `operation`. A signal's owner is never null: network_signal_post is the one
// function that makes a signal operation, and it sets the owner.
NetworkPollResult translate(NetworkOperation* operation) noexcept {
    NetworkPollResult result{};
    result.state = NetworkPollState::completion;
    NetworkCompletion& completion = result.completion;
    const NetworkOperationKind kind = operation->kind;
    completion.kind = kind;
    if (kind == NetworkOperationKind::resolve) {
        translate_resolver(operation, &result);
        return result;
    }
    completion.transferred = operation->transferred;
    completion.native_error = operation->native_error;
    completion.succeeded = operation->succeeded;
    if (kind == NetworkOperationKind::signal) {
        auto* signal = static_cast<NetworkSignal*>(operation->owner);
        completion.signal = signal;
        completion.signal_value = signal->value;
        InterlockedExchange(&signal->pending, 0);
    } else if (kind == NetworkOperationKind::file_read || kind == NetworkOperationKind::file_write) {
        translate_file(operation, &result);
    } else if (kind == NetworkOperationKind::datagram_receive || kind == NetworkOperationKind::datagram_send) {
        translate_datagram(operation, &result);
    } else {
        translate_connection(operation, &result);
    }
    return result;
}

} // namespace

namespace net_detail {

void complete(NetworkLoop* loop, NetworkOperation* operation, bool succeeded, u32 transferred,
              i32 native_error) noexcept {
    operation->succeeded = succeeded;
    operation->transferred = transferred;
    operation->native_error = native_error;
    ready_append(loop, operation);
}

void post(NetworkLoop* loop, NetworkOperation* operation, bool succeeded, u32 transferred, i32 native_error) noexcept {
    operation->succeeded = succeeded;
    operation->transferred = transferred;
    operation->native_error = native_error;
    NetworkOperation* head = __atomic_load_n(&loop->posted, __ATOMIC_RELAXED);
    do {
        operation->next = head;
    } while (!__atomic_compare_exchange_n(&loop->posted, &head, operation, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    const u64 one = 1;
    sys_write(loop->wake, &one, sizeof(one));
}

} // namespace net_detail
