# Runtime Model

## Runtime

Global owner of the Wasmtime engine and runtime-wide infrastructure.

Implemented and planned responsibilities include:

- Wasmtime Engine/configuration
- global compiled-module caches
- Phase 09 service registry, root policy and default providers
- diagnostics
- platform services

## Realm

A lifecycle/security boundary that can restrict child Programs. Phase 09 creates a Realm service scope inheriting the Runtime scope.

Typical use cases include isolating multiple tenants, applications, plugins, or host-defined sandboxes.

## Program

A logical executable environment.

A Program may own or reference:

- module graph
- memory model
- service authority and service-scoped resource accounts (Phase 09)
- main execution domain
- worker execution domains

## ExecutionDomain

An execution lane centered around a Wasmtime Store and the objects that belong to that Store.

Phase 09 associates the MainDomain with its Program service scope. Direct,
async and graph instantiation create distinct child Instance scopes. Repeated
graph lookup returns handles to the same scope. The service registry does not
own a Store or Wasmtime object. See [Services](services-capabilities-providers.md)
for explicit host-handle lifetime and threading rules.

Direct Wasmtime objects such as functions and instances cannot be assumed to be portable across Stores.

This matters for:

- direct module linking
- threads
- async Store rules
- `NEXUS_WASM` function tables
- Store-local caches
