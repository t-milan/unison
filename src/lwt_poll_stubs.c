/* Unison file synchronizer: src/lwt_poll_stubs.c
 * POSIX poll(2) backend for Lwt_engine.poll_based, eliminating the 1024-FD
 * select(2) limit on Linux/macOS/BSD even when libev is unavailable.
 */

#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/fail.h>
#include <caml/unixsupport.h>
#include <caml/threads.h>

#ifdef _WIN32

CAMLprim value unison_posix_poll(value fds, value timeout) {
  CAMLparam2(fds, timeout);
  caml_failwith("unison_posix_poll is not used on Windows");
  CAMLreturn(Val_emptylist);
}

#else

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>

CAMLprim value unison_posix_poll(value fds_val, value timeout_val) {
  CAMLparam2(fds_val, timeout_val);
  CAMLlocal3(cur, result, elem);

  size_t count = 0;
  for (cur = fds_val; cur != Val_emptylist; cur = Field(cur, 1)) {
    count++;
  }

  double t = Double_val(timeout_val);
  int timeout_ms;
  if (t < 0.0) {
    timeout_ms = -1;
  } else if (t >= 2147483.0) {
    timeout_ms = 2147483000;
  } else {
    timeout_ms = (int)ceil(t * 1000.0);
  }

  struct pollfd stack_pfds[64];
  struct pollfd *pfds = stack_pfds;
  if (count > 64) {
    pfds = (struct pollfd *)malloc(count * sizeof(struct pollfd));
    if (pfds == NULL) {
      caml_raise_out_of_memory();
    }
  }

  size_t i = 0;
  for (cur = fds_val; cur != Val_emptylist; cur = Field(cur, 1), i++) {
    value entry = Field(cur, 0);
    pfds[i].fd = Int_val(Field(entry, 0));
    short ev = 0;
    if (Bool_val(Field(entry, 1))) ev |= POLLIN;
    if (Bool_val(Field(entry, 2))) ev |= POLLOUT;
    pfds[i].events = ev;
    pfds[i].revents = 0;
  }

  caml_enter_blocking_section();
  int rc = poll(pfds, (nfds_t)count, timeout_ms);
  int saved_errno = errno;
  caml_leave_blocking_section();

  if (rc < 0) {
    if (pfds != stack_pfds) free(pfds);
    caml_unix_error(saved_errno, "poll", Nothing);
  }

  result = Val_emptylist;
  if (rc > 0) {
    for (size_t j = count; j > 0; j--) {
      size_t idx = j - 1;
      short rev = pfds[idx].revents;
      if (rev != 0) {
        int readable = (rev & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) != 0;
        int writable = (rev & (POLLOUT | POLLERR | POLLHUP | POLLNVAL)) != 0;
        if (readable || writable) {
          elem = caml_alloc_tuple(3);
          Store_field(elem, 0, Val_int(pfds[idx].fd));
          Store_field(elem, 1, Val_bool(readable));
          Store_field(elem, 2, Val_bool(writable));
          value cons = caml_alloc_small(2, Tag_cons);
          Field(cons, 0) = elem;
          Field(cons, 1) = result;
          result = cons;
        }
      }
    }
  }

  if (pfds != stack_pfds) free(pfds);
  CAMLreturn(result);
}

#endif
