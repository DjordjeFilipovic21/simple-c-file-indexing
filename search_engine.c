#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <ctype.h>
#include <unistd.h>

#define MAX_WORD_LEN 64
#define HASH_CAPACITY 101


typedef struct {
    char* filename;
    char** context;
    int occurrence_count;
    int context_capacity;
} WordOccurrence;

typedef struct {
    char* word;
    WordOccurrence* occurrences;
    int occurrence_count;
    int occurrence_capacity;
} HashEntry;

typedef struct {
    HashEntry** entries;
    int size;
    int capacity;
} HashMap;

typedef struct {
    HashMap* map;
    char* filename;
} WorkerArgs;

// globalna lista cenzurisanih reči
char** censored_words = NULL;
int censored_count = 0;

pthread_mutex_t print_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t map_mutex = PTHREAD_MUTEX_INITIALIZER;


// proveri da li je reč cenzurisana
int is_censored(const char* word) {
    for (int i = 0; i < censored_count; i++) {
        if (strcmp(word, censored_words[i]) == 0) return 1;
    }
    return 0;
}

// hash funkcija
unsigned int hash_function(const char* str) {
    unsigned int hash = 5381;
    int c;
    while ((c = *str++))
        hash = ((hash << 5) + hash) + c;
    return hash;
}

// kreiranje HashMape
HashMap* create_hash_map(int capacity) {
    HashMap* map = malloc(sizeof(HashMap));
    map->capacity = capacity;
    map->size = 0;
    map->entries = calloc(capacity, sizeof(HashEntry*));
    return map;
}

// oslobađanje mape
void free_hash_map(HashMap* map) {
    for (int i = 0; i < map->capacity; i++) {
        HashEntry* entry = map->entries[i];
        if (entry) {
            free(entry->word);
            for (int j = 0; j < entry->occurrence_count; j++) {
                free(entry->occurrences[j].filename);
                for (int k = 0; k < entry->occurrences[j].occurrence_count; k++) {
                    free(entry->occurrences[j].context[k]);
                }
                free(entry->occurrences[j].context);
            }
            free(entry->occurrences);
            free(entry);
        }
    }
    free(map->entries);
    free(map);
}

WordOccurrence* get_word_occurrences(HashMap* map, const char* word) {
    unsigned int index = hash_function(word) % map->capacity;
    HashEntry* entry = map->entries[index];
    while (entry) {
        if (strcmp(entry->word, word) == 0) {
            return entry->occurrences;
        }
        index = (index + 1) % map->capacity;
        entry = map->entries[index];
    }
    return NULL;
}

// dodavanje reči i konteksta
void add_word_occurrence(HashMap* map, const char* word, const char* filename, const char* sentence) {


    if (is_censored(word)) return;
    if (!sentence || strlen(sentence) == 0) return;

    unsigned int index = hash_function(word) % map->capacity;
    while (map->entries[index]) {
        if (strcmp(map->entries[index]->word, word) == 0) break;
        index = (index + 1) % map->capacity;
    }


    HashEntry* entry = map->entries[index];
    if (!entry) {
        entry = malloc(sizeof(HashEntry));
        entry->word = strdup(word);
        entry->occurrence_capacity = 4;
        entry->occurrence_count = 0;
        entry->occurrences = malloc(entry->occurrence_capacity * sizeof(WordOccurrence));
        map->entries[index] = entry;
        map->size++;
    }


    // nađi ili dodaj novi fajl
    for (int i = 0; i < entry->occurrence_count; i++) {
        if (strcmp(entry->occurrences[i].filename, filename) == 0) {
            if (entry->occurrences[i].occurrence_count == entry->occurrences[i].context_capacity) {
                entry->occurrences[i].context_capacity *= 2;
                entry->occurrences[i].context = realloc(entry->occurrences[i].context, entry->occurrences[i].context_capacity * sizeof(char*));
            }
            entry->occurrences[i].context[entry->occurrences[i].occurrence_count++] = strdup(sentence);
            return;
        }
    }

    // dodaj novi WordOccurrence
    if (entry->occurrence_count == entry->occurrence_capacity) {
        entry->occurrence_capacity *= 2;
        entry->occurrences = realloc(entry->occurrences, entry->occurrence_capacity * sizeof(WordOccurrence));
    }

    WordOccurrence new_occurrence;
    new_occurrence.filename = strdup(filename);
    new_occurrence.occurrence_count = 1;
    new_occurrence.context_capacity = 4;
    new_occurrence.context = malloc(new_occurrence.context_capacity * sizeof(char*));
    new_occurrence.context[0] = strdup(sentence);
    entry->occurrences[entry->occurrence_count++] = new_occurrence;
}

void* thread_indexing(void* _args) {
    WorkerArgs* args = (WorkerArgs*)_args;

    FILE* file = fopen(args->filename, "r");
    if (!file) {
        perror("Fajl nije pronađen");
        return NULL;
    }


    fseek(file, 0, SEEK_END);
    long fsize = ftell(file);
    rewind(file);

    char* buffer = malloc(fsize + 1);

    if (!buffer) {
        perror("Neuspešna alokacija memorije");

        fclose(file);
        return NULL;
    }

    fread(buffer, 1, fsize, file);
    buffer[fsize] = '\0';
    fclose(file);


    char *saveptr_sent;
    char* sentence = strtok_r(buffer, ".!?", &saveptr_sent);
    int sentence_count = 0;


    while (sentence) {


        int skip_sentence = 0;

        char* tmp1 = strdup(sentence);
        char *saveptr_word;
        char *word = strtok_r(tmp1, " ,.;:!?()\n\r\t", &saveptr_word);
        while (word) {
            char clean[MAX_WORD_LEN];
            int k = 0;
            for (int i = 0; word[i] && k < MAX_WORD_LEN - 1; i++) {
                if (isalnum(word[i])) clean[k++] = tolower(word[i]);
            }
            clean[k] = '\0';

            if (is_censored(clean)) {
                skip_sentence = 1;
                break;
            }
            word = strtok_r(NULL, " ,.;:!?()\n\r\t", &saveptr_word);
        }
        free(tmp1);
        char *saveptr_word2;
        if (!skip_sentence) {
            char* tmp2 = strdup(sentence);
            word = strtok_r(tmp2, " ,.;:!?()\n\r\t", &saveptr_word2);
            while (word) {
                char clean[MAX_WORD_LEN];
                int k = 0;
                for (int i = 0; word[i] && k < MAX_WORD_LEN - 1; i++) {
                    if (isalnum(word[i])) clean[k++] = tolower(word[i]);
                }
                clean[k] = '\0';
                add_word_occurrence(args->map, clean, args->filename, sentence);
                word = strtok_r(NULL, " ,.;:!?()\n\r\t", &saveptr_word2);
            }
            free(tmp2);
        }
        sentence = strtok_r(NULL, ".!?", &saveptr_sent);

    }
    free(buffer);
    return NULL;
}


void search_word(HashMap* map, const char* word) {
    char clean[MAX_WORD_LEN];
    int k = 0;
    for (int i = 0; word[i] && k < MAX_WORD_LEN - 1; i++) {
        if (isalnum(word[i])) clean[k++] = tolower(word[i]);
    }
    clean[k] = '\0';

    unsigned int index = hash_function(clean) % map->capacity;
    unsigned int original_index = index;
    HashEntry* entry = map->entries[index];

    while (entry) {
        if (strcmp(entry->word, clean) == 0) {
            pthread_mutex_lock(&print_mutex);
            printf("Reč '%s' je pronađena u:\n", clean);
            for (int i = 0; i < entry->occurrence_count; i++) {
                printf("- %s - %d puta:\n", entry->occurrences[i].filename, entry->occurrences[i].occurrence_count);
                for (int j = 0; j < entry->occurrences[i].occurrence_count; j++) {
                    printf("    \"%s\"\n", entry->occurrences[i].context[j]);
                }
            }
            pthread_mutex_unlock(&print_mutex);
            return;
        }

        index = (index + 1) % map->capacity;

        // ako smo dosil do null
        if (index == original_index || map->entries[index] == NULL) break;

        entry = map->entries[index];
    }

    printf("Reč '%s' nije pronađena.\n", clean);

}

// učitavanje cenzurisanih reči
void load_censored_words(const char* filepath) {
    FILE* f = fopen(filepath, "r");
    if (!f) return;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);

    char* buffer = malloc(size + 1);
    fread(buffer, 1, size, f);
    buffer[size] = '\0';

    char* token = strtok(buffer, " \n\r\t");
    while (token) {
        censored_words = realloc(censored_words, (censored_count + 1) * sizeof(char*));
        censored_words[censored_count++] = strdup(token);
        token = strtok(NULL, " \n\r\t");
    }

    fclose(f);
    free(buffer);
}

int main(int argc, char** argv) {
    HashMap* global_map = create_hash_map(HASH_CAPACITY);
    pthread_t threads[128];
    int thread_count = 0;

    if (argc == 2) {
        load_censored_words(argv[1]);
    }

    char command[256];
    while (1) {
        printf(">>> ");
        if (!fgets(command, sizeof(command), stdin)) break;

        if (strncmp(command, "_index_", 7) == 0) {
            char* filename = strtok(command + 7, " \n");
            if (filename) {
                WorkerArgs* args = malloc(sizeof(WorkerArgs));
                args->map = global_map;
                args->filename = strdup(filename);
                pthread_create(&threads[thread_count++], NULL, thread_indexing, args);
            }
        } else if (strncmp(command, "_search_", 8) == 0) {
            char* word = strtok(command + 8, " \n");
            if (word) search_word(global_map, word);
        } else if (strncmp(command, "_stop_", 6) == 0) {
            break;
        }
    }

    for (int i = 0; i < thread_count; i++) pthread_join(threads[i], NULL);

    free_hash_map(global_map);
    for (int i = 0; i < censored_count; i++) free(censored_words[i]);
    free(censored_words);
    return 0;
}
