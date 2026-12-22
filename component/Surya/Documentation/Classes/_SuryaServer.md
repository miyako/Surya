# _SuryaServer (internal convention)

Starts, uses and stops the one persistent `surya-cli` server of the application.
The process belongs to the worker `surya_server`; the component's `Storage.surya_4d.server`
holds only its state, port, token and configuration signature. Use the public
methods of [Surya](Surya.md).
