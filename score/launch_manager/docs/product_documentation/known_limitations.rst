..
   # *******************************************************************************
   # Copyright (c) 2026 Contributors to the Eclipse Foundation
   #
   # See the NOTICE file(s) distributed with this work for additional
   # information regarding copyright ownership.
   #
   # This program and the accompanying materials are made available under the
   # terms of the Apache License Version 2.0 which is available at
   # https://www.apache.org/licenses/LICENSE-2.0
   #
   # SPDX-License-Identifier: Apache-2.0
   # *******************************************************************************

Known Limitations
*****************

General
-------

* Linux: processes launched by the Launch Manager inherit no file descriptors besides stdin, stdout, stderr and the
  descriptor for reporting kRunning. The child marks all other descriptors close-on-exec with ``close_range()``
  before it executes the configured executable. This requires Linux 5.11 or later, and a seccomp profile of the
  Launch Manager must not block ``close_range``. If the call fails, the child exits with ``EXIT_FAILURE`` and the
  launch fails.

Component
---------

* The case where a process does not terminate in response to SIGKILL is not yet fully handled. See https://github.com/eclipse-score/lifecycle/issues/1079
  The intended behavior is subject to discussion.
* Components that start a process which daemonizes (qnx: procmgr_daemon(), linux: daemon()) are not fully supported.
  These components have to be configured as self-terminating and Launch Manager will consider them terminated after the daemonization.

Run Target
----------

* The ``recovery_action`` only supports ``switch_run_target`` with the
  ``run_target`` set to ``fallback_run_target``.

Recovery Actions
----------------

* The ``recovery_action`` ``switch_run_target`` only supports the ``run_target``
  set to ``fallback_run_target``. The proper recovery action to switch to a different run target is not yet implemented.
* There is no limit on the number of ``restart`` recovery actions over time. Each
  unexpected termination outside of a Run Target activation triggers a new recovery with
  the full ``activation_retry_attempts`` budget, so a component that reliably reaches
  the Ready State and then terminates is restarted indefinitely.

.. _lm_known_limitations_state_manager_connection:

State Manager connection (ILmControl)
-------------------------------------

* At most one State Manager (one ``ILmControl`` instance) is connected. A restarted State Manager is admitted once
  the previous connection is closed. On Linux a process forked by the old State Manager can keep that connection
  open.
* Only processes the Launch Manager launched directly for a ``State_Manager`` component are admitted. A wrapper
  that starts the State Manager as a child is not admitted, and neither is a manual start.
* The Launch Manager rejects every connection it does not admit, also one from the State Manager before the Launch
  Manager knows its pid. ``wait_for_connection()`` connects again, with a 5 ms pause between attempts, until its
  timeout; a process that is never admitted (e.g. a second State Manager) therefore fails only at the timeout, not at
  once. A request without a connection makes a single attempt and waits up to 500 ms for it.
* ``wait_for_connection()`` may return later than its timeout: it checks the stop token at least every 10 ms, closing a
  rejected connection takes 10 ms or more, and an accepted attempt waits for the reply to its first request without a
  timeout.
* While the Launch Manager does not listen, message_passing retries the connection at intervals growing from 50 ms to
  5 s, so a State Manager that waits long before the Launch Manager listens connects up to 5 s late. The Launch
  Manager listens before it launches any process, so this matters only for a Launch Manager that is not running.
* Each connection attempt costs the Launch Manager one heap allocation and release (message_passing allocates the
  connection before it decides about it), so a local process that connects in a loop causes allocation churn and
  CPU load in the Launch Manager.
* The pid is the identity. A pid the operating system reuses before the Launch Manager handled the termination of
  the State Manager is taken for the State Manager.
* Activation results are notifications without buffering: a State Manager that is not connected misses them,
  including the result of the initial activation if it registers the callback after reporting kRunning.
* Requests from inside the activation callback fail with ``kCommunicationError``. The callback may run before
  ``activate_run_target()`` returns.
* Linux:

  * reads and writes block; half a request stalls the endpoint thread of the Launch Manager;
  * a State Manager that stops reading blocks the main loop of the Launch Manager once its socket buffer is full;
  * the abstract socket has no access control: another process can occupy the endpoint before the Launch Manager
    starts, or take its place after the Launch Manager terminated.

* QNX:

  * a notification fails after 16 queued results, and that result is lost.

* A process launched for a ``State_Manager`` component can open further connections while no State Manager is
  admitted yet; they stay open until it closes them.
* There is no request timeout and no protocol version: the State Manager and the Launch Manager must come from the
  same release.

.. _lm_known_limitations_watchdog:

Watchdog
--------

* The default watchdog implementation is a placeholder that does not service any watchdog. A proper default implementation will be provided later.
* Not all required health checks are implemented. A serviced watchdog merely means that the main loop of the Launch Manager works.
* The minimum watchdog servicing interval is not yet configurable, but hardcoded in `score/launch_manager/src/daemon/src/common/constants.hpp` with constant `kMainLoopCycleTimeMs`.
