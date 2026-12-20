#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
exec bash "$(dirname "$0")/test-wire.sh" rmtfs-pong "$@"
