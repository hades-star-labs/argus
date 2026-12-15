# Python with LLVM's objdump, for the name index (pipeline/name-index).
FROM python:3.14-slim
RUN apt-get update && apt-get install -y --no-install-recommends llvm && rm -rf /var/lib/apt/lists/*
ENV OBJDUMP=llvm-objdump PYTHONDONTWRITEBYTECODE=1
