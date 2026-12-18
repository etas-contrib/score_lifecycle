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

.. _lm_integration:

Integration
***********

Configuration
=============

The **Launch Manager** is currently configured with a single json file.
See :ref:`lm_config` and :ref:`lm_config_examples` for details about the **Launch Manager** configuration format.

.. _lm_integration_generating_flatbuffer_file:

Generating flatbuffer file
--------------------------

The json configuration has to be converted to a flatbuffer file before it can
be used by the **Launch Manager**.

The provided bazel function ``launch_manager_config`` handles the compilation
of the json configuration to flatbuffer files.

.. code-block:: python

   load("@score_lifecycle//:defs.bzl", "launch_manager_config")

   # This is your launch manager json configuration
   exports_files(["lm_config.json"])

   # Afterwards, you can refer to the generated flatbuffer files with :example_config_gen
   # The generated flatbuffer file has identical as the json configuration file, but with ".bin" file ending (example: "lm_config.bin")
   launch_manager_config(
       name ="example_config_gen",
       config="//scripts/config_mapping:lm_config.json"
   )

.. _lm_integration_location_of_configuration_file:

Location of the configuration file
----------------------------------

The **Launch Manager** can be started with a CLI flag defining the absolute or
relative path to the configuration file:

``launch_manager -c <config path>``

Example: ``launch_manager -c /opt/launch_manager/etc/lm_config.bin``

If ``-c`` is not specified, the **Launch Manager** will attempt to load the
configuration from the default path ``etc/launch_manager_config.bin``.

Watchdog
--------

The **Launch Manager** services the watchdog implementation once per main loop iteration.
The main loop iteration time is currently hardcoded, see :ref:`known limitations <lm_known_limitations_watchdog>` for details.
In case of a critical error detected by the **Launch Manager**, the **Launch Manager** process aborts.

The default watchdog implementation is currently a placeholder that does not service any watchdog.
A proper default implementation will be provided later.
The integrator can already provide a custom watchdog implementation (see below) to supervise the **Launch Manager**.


Custom implementation
^^^^^^^^^^^^^^^^^^^^^

To connect the **Launch Manager** to a watchdog (e.g. a hardware watchdog device), a custom implementation can be provided.

A custom implementation is a ``cc_library`` that implements the interface
``@score_lifecycle//score/launch_manager:watchdog_interface_cc``.
Select it with the label flag:

``--@score_lifecycle//config:watchdog_impl=//my/pkg:my_custom_watchdog``


State Manager connection
------------------------

The State Manager controls the **Launch Manager** through ``ILmControl``
(``//score/launch_manager:control_cc``). The connection uses
``score::message_passing`` from ``score_communication`` and needs no configuration:

* The **Launch Manager** listens on the endpoint ``lm/lm_control``. On Linux this is the abstract Unix
  domain socket ``lm/lm_control``, on QNX the resource manager path ``/mw_com/message_passing/lm/lm_control``.
* Only a process the **Launch Manager** launched for a component with ``application_type`` ``State_Manager``
  is admitted, and only one at a time. The **Launch Manager** identifies the process by the pid the kernel reports
  for the connection. A wrapper script that starts the State Manager as a child, or a State Manager started by
  hand, is not admitted.
* ``ILmControl::Create()`` requires a non-empty instance specifier, but ignores its value. No ``mw::com``
  configuration and no ``mw::com`` runtime initialization are needed.
* Register the activation callback with ``register_run_target_activation_callback()`` and connect with
  ``wait_for_connection()`` before reporting kRunning. Registering only stores the callback; results are not
  buffered, so a State Manager that connects later misses the result of the initial activation. A request without
  a connection makes one attempt to connect and waits up to 500 ms for it.
* The State Manager and the **Launch Manager** must come from the same release: the protocol has no version field.

See :ref:`lm_known_limitations_state_manager_connection` for the limitations of the connection.

Implementation
==============

Starting a process
------------------

A reporting process must signal to the Launch Manager that it has
started successfully by calling the lifecycle API for the language it is
implemented in.

A ``ready_timeout_ms`` can be configured for each component.
If the process does not report ``Running`` within that timeout, the Launch
Manager terminates the process and registers an error.

Stopping a process
------------------

A process can be configured to terminate in 2 ways:

-  **Self-terminating** - The process terminates whenever it wants.
-  **Non-self-terminating** - The process remains alive until LCM requests the process to end using a ``SIGTERM`` signal.

For a process to support being terminated by LCM, it needs to respond to
a ``SIGTERM`` signal by ending ongoing tasks, freeing resources and
exiting.
Note that a **Self-terminating** process also receives the ``SIGTERM`` signal when LCM
decides to deactivate it.

If a process does not terminate after receiving a ``SIGTERM``, and a
``shutdown_timeout_ms`` is configured, then after the timeout is fired a
``SIGKILL`` is sent and the process is forcefully terminated.

Examples
--------

.. dropdown:: C Reporting Process

   .. literalinclude:: examples/c_reporting_process.c
      :language: c

.. dropdown:: C++ Reporting Process

   .. literalinclude:: examples/cpp_reporting_process.cpp
      :language: cpp

.. dropdown:: Rust Reporting Process

   .. literalinclude:: examples/rust_reporting_process.rs
      :language: rust


The **Lifecycle Interface** also offers the ``run_application`` API, which
removes the boilerplate from a reporting process.

It:
-  Handles the ``SIGTERM`` signal.
-  Structures the application into an initialization phase and a running phase.
-  Reports the ``Running`` state in the background once initialization is done.

.. dropdown:: C++ Lifecycle Application

   .. literalinclude:: examples/cpp_lifecycle_application.cpp
      :language: cpp


State management
----------------

A **State Manager** is an application that decides which run-targets shall be
active by communicating with the Launch Manager using the ``ILmControl``
interface.
The **State Manager** is itself a managed component.
Before calling ``activate_run_target``, it must report the Running state to the
Launch Manager via any of the **Lifecycle Interfaces**.
Otherwise, the Launch Manager does not consider the State
Manager ready, which can lead to errors.

Additionally, the State Manager component must have
``application_profile.application_type`` set to ``State_Manager``.

Example
^^^^^^^

.. dropdown:: State Manager example

   .. literalinclude:: examples/example_state_manager.cpp
      :language: cpp
